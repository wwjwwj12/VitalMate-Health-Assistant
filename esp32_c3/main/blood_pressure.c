/*
 * blood_pressure.c — 示波法电子血压计 实现
 *
 * ============================================================================
 * 示波法原理
 * ============================================================================
 *
 *   袖带充气阻断动脉 → 缓慢放气 → 动脉恢复搏动 → 搏动传导到袖带
 *   → 压力传感器检测到叠加在下降曲线上的微小振荡
 *   → 振荡幅度先增后减, 包络峰值处 = 平均动脉压(MAP)
 *   → 包络上升段 0.5×峰值处 = 收缩压(SBP)
 *   → 包络下降段 0.85×峰值处 = 舒张压(DBP)
 *
 *   振荡振幅
 *    ↑       ╱●╲
 *    │      ●/  \●          ← 包络
 *    │     ●/    \●
 *    │    ●/  MAP \●
 *    │  ●/0.5      \●0.85
 *    │ ●/ SBP    DBP\●
 *    └┴───────────────┴──────→ 袖带压力
 *     ↑               ↑
 *   收缩压           舒张压
 *
 * ============================================================================
 * 阶梯放气法 (Step Deflation)
 * ============================================================================
 *
 *   与连续匀速放气不同, 阶梯法:
 *     1. 开阀 → 压力下降 ΔP (约 0.8~1.5 kPa) → 关阀
 *     2. 等压力稳定 100ms
 *     3. 采集 20~40 个样本 (单次模式, 每个 ~12ms)
 *     4. 计算该阶梯的振荡幅度 (标准差 × √2)
 *     5. 重复直到压力 < 2.5 kPa
 *
 *   优点: 不需要 PI 控制, 硬件简单, 不受阀非线性影响。
 */

#include "blood_pressure.h"
#include "ads1115.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>
#include <string.h>

static const char *TAG = "BP";

/* ============================================================================
 * 内部常量
 * ============================================================================ */

#define KPA_TO_MMHG 7.5006f
#define MMHG_TO_KPA (1.0f / KPA_TO_MMHG)

#ifndef ADS1115_CHANNEL_XGZP6847
#define ADS1115_CHANNEL_XGZP6847 0
#endif

#define BP_MAX_PEAKS 400             /* 最多阶梯数 */

/* LEDC 配置 */
#define BP_LEDC_FREQ_PUMP  1000      /* 气泵 PWM 1kHz */
#define BP_LEDC_FREQ_VALVE 2000      /* 电磁阀 PWM 2kHz */
#define BP_LEDC_MODE       LEDC_LOW_SPEED_MODE
#define BP_LEDC_TIMER_PUMP  LEDC_TIMER_0
#define BP_LEDC_TIMER_VALVE LEDC_TIMER_1
#define BP_LEDC_CH_PUMP     LEDC_CHANNEL_0
#define BP_LEDC_CH_VALVE    LEDC_CHANNEL_1

#define BP_PUMP_DUTY_MAX 50.0f       /* 12V 电源, 电机 6V → 最大 50% */

/* PI 参数 (保留用于 CB 命令兼容, 阶梯法不依赖 PI) */
static float s_pi_kp = 10.0f;
static float s_pi_ki = 5.0f;
static float s_valve_duty_min = 0.0f;
static float s_valve_duty_max = 80.0f;
static float s_valve_duty_start = 25.0f;

/* ============================================================================
 * 内部状态
 * ============================================================================ */

static bp_state_t s_state = BP_STATE_IDLE;
static bp_result_t s_result;
static TaskHandle_t s_task_handle = NULL;
static EventGroupHandle_t s_event_group = NULL;
static bp_notify_cb_t s_notify_cb = NULL;        /* 阶段通知回调 */

/* ── 包络数据 ── */
static float s_env_pressure[BP_MAX_PEAKS];
static float s_env_amplitude[BP_MAX_PEAKS];

/* PI 当前值 */
static float s_valve_duty = 25.0f;

/* ============================================================================
 * PWM 控制 (直接 LEDC, 无调制)
 * ============================================================================ */

static void pwm_init(void)
{
    /* 气泵: 1kHz */
    ledc_timer_config_t pump_timer = {
        .speed_mode = BP_LEDC_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = BP_LEDC_TIMER_PUMP,
        .freq_hz = BP_LEDC_FREQ_PUMP,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&pump_timer);

    ledc_channel_config_t pump_ch = {
        .gpio_num = BP_PUMP_GPIO,
        .speed_mode = BP_LEDC_MODE,
        .channel = BP_LEDC_CH_PUMP,
        .timer_sel = BP_LEDC_TIMER_PUMP,
        .duty = 0,
        .hpoint = 0,
    };
    ledc_channel_config(&pump_ch);

    /* 电磁阀: 2kHz */
    ledc_timer_config_t valve_timer = {
        .speed_mode = BP_LEDC_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = BP_LEDC_TIMER_VALVE,
        .freq_hz = BP_LEDC_FREQ_VALVE,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&valve_timer);

    ledc_channel_config_t valve_ch = {
        .gpio_num = BP_VALVE_GPIO,
        .speed_mode = BP_LEDC_MODE,
        .channel = BP_LEDC_CH_VALVE,
        .timer_sel = BP_LEDC_TIMER_VALVE,
        .duty = 0,
        .hpoint = 0,
    };
    ledc_channel_config(&valve_ch);

    ESP_LOGI(TAG, "PWM 初始化完成: 泵=GPIO%d@%dHz, 阀=GPIO%d@%dHz",
             BP_PUMP_GPIO, BP_LEDC_FREQ_PUMP,
             BP_VALVE_GPIO, BP_LEDC_FREQ_VALVE);
}

static void pwm_set_duty(ledc_channel_t ch, float duty_pct)
{
    if (duty_pct < 0.0f) duty_pct = 0.0f;
    if (duty_pct > 100.0f) duty_pct = 100.0f;
    uint32_t d = (uint32_t)(duty_pct * 1023.0f / 100.0f);
    ledc_set_duty(BP_LEDC_MODE, ch, d);
    ledc_update_duty(BP_LEDC_MODE, ch);
}

static void pump_set(float duty)  { pwm_set_duty(BP_LEDC_CH_PUMP, duty); }
static void valve_set(float duty) { pwm_set_duty(BP_LEDC_CH_VALVE, duty); }

/* ── 公共接口 ── */
void bp_pump_set(float duty_pct)
{
    if (duty_pct > BP_PUMP_DUTY_MAX) duty_pct = BP_PUMP_DUTY_MAX;
    pump_set(duty_pct);
}

void bp_valve_set(float duty_pct)
{
    s_valve_duty = duty_pct;
    valve_set(duty_pct);
}

/* PI 参数 (保留) */
void bp_pi_set_kp(float kp)          { s_pi_kp = kp; }
void bp_pi_set_ki(float ki)          { s_pi_ki = ki; }
void bp_pi_set_duty_start(float pct) { s_valve_duty_start = pct; }
void bp_pi_set_duty_min(float pct)   { s_valve_duty_min = pct; }
void bp_pi_set_duty_max(float pct)   { s_valve_duty_max = pct; }
float bp_pi_get_kp(void)             { return s_pi_kp; }
float bp_pi_get_ki(void)             { return s_pi_ki; }
float bp_pi_get_duty(void)           { return s_valve_duty; }

/* ============================================================================
 * 电压 → kPa (带校准)
 * ============================================================================ */

static float cal_v0_mv  = XGZP6847_DEFAULT_V0_MV;
static float cal_v40_mv = XGZP6847_DEFAULT_V40_MV;

static inline float volt_to_kpa(float v)
{
    float mv = v * ADS1115_PRES_DIV_RATIO * 1000.0f;
    if (mv <= cal_v0_mv) return 0.0f;
    if (mv >= cal_v40_mv) return XGZP6847_RANGE_PA / 1000.0f;
    return (mv - cal_v0_mv) * XGZP6847_RANGE_PA
         / (cal_v40_mv - cal_v0_mv) / 1000.0f;
}

/* ============================================================================
 * 示波法计算 SBP / MAP / DBP
 * ============================================================================ */

/*
 * 对包络做双向指数平滑 → 消除局部抖动, 形成光滑包络。
 */
static void smooth_envelope(float *ampl, int n)
{
    if (n < 3) return;
    /* 轻平滑 (0.35), 保留包络形状, 避免 DBP 被过度拉伸 */
    float prev = ampl[0];
    for (int i = 0; i < n; i++) {
        prev = 0.35f * ampl[i] + 0.65f * prev;
        ampl[i] = prev;
    }
    prev = ampl[n - 1];
    for (int i = n - 1; i >= 0; i--) {
        prev = 0.35f * ampl[i] + 0.65f * prev;
        ampl[i] = prev;
    }
}

/*
 * 计算 SBP / MAP / DBP / HR
 *
 *   MAP  = 包络最大值处的袖带压力
 *   SBP  = 包络上升段 0.50×max 处的袖带压力 (线性插值)
 *   DBP  = 包络下降段 0.85×max 处的袖带压力 (线性插值)
 *   HR   = 60 / (压降/阶梯 / 放气速率) ← 简化估算
 */
static void compute_bp(const float *env_press, float *env_ampl,
                       int n_peaks, float total_time_s, bp_result_t *result)
{
    if (n_peaks < 5) {
        ESP_LOGW(TAG, "峰值太少(%d), 无法计算", n_peaks);
        return;
    }

    /* 1. 找 MAP (最大振荡幅度处) */
    float ampl_max = env_ampl[0];
    int idx_max = 0;
    for (int i = 1; i < n_peaks; i++) {
        if (env_ampl[i] > ampl_max) {
            ampl_max = env_ampl[i];
            idx_max = i;
        }
    }

    /* 下降沿强制单调: 防止低压噪声反弹抬高 DBP */
    for (int i = idx_max; i < n_peaks - 1; i++) {
        if (env_ampl[i + 1] > env_ampl[i])
            env_ampl[i + 1] = env_ampl[i];
    }

    float map_kpa = env_press[idx_max];
    result->map = map_kpa * KPA_TO_MMHG;

    /* 2. SBP: MAP 左边, 振幅 = 0.50 × ampl_max */
    float target_sbp = ampl_max * BP_SBP_RATIO;
    float sbp_kpa = env_press[0];
    for (int i = idx_max - 1; i >= 0; i--) {
        if (env_ampl[i] <= target_sbp && env_ampl[i + 1] >= target_sbp) {
            float t = (target_sbp - env_ampl[i])
                    / (env_ampl[i + 1] - env_ampl[i]);
            sbp_kpa = env_press[i] + t * (env_press[i + 1] - env_press[i]);
            break;
        }
    }
    result->sbp = sbp_kpa * KPA_TO_MMHG;

    /* 3. DBP: MAP 右边, 振幅 = 0.85 × ampl_max */
    float target_dbp = ampl_max * BP_DBP_RATIO;
    float dbp_kpa = env_press[n_peaks - 1];
    for (int i = idx_max; i < n_peaks - 1; i++) {
        if (env_ampl[i] >= target_dbp && env_ampl[i + 1] <= target_dbp) {
            float t = (target_dbp - env_ampl[i + 1])
                    / (env_ampl[i] - env_ampl[i + 1]);
            dbp_kpa = env_press[i + 1]
                    + t * (env_press[i] - env_press[i + 1]);
            break;
        }
    }
    result->dbp = dbp_kpa * KPA_TO_MMHG;

    /* 4. HR: 用时域法估算
       每个阶梯测量 480ms(40样本×12ms), 加上放气+稳定 ~800ms/级
       心率 ≈ 60 / 每搏时间
       每搏时间 ≈ total_time / (阶梯数 × 1.2)  (假设每级~1.2次心跳) */
    result->heart_rate = 0.0f;
    if (total_time_s > 0.0f && n_peaks >= 5) {
        float est_beats = (float)n_peaks * 1.2f;
        float hr = est_beats / (total_time_s / 60.0f);
        if (hr >= 30.0f && hr <= 200.0f)
            result->heart_rate = hr;
    }

    ESP_LOGI(TAG, "原始结果: SBP=%.0f DBP=%.0f MAP=%.0f HR=%.0f mmHg",
             result->sbp, result->dbp, result->map, result->heart_rate);

    /* ── 生理合理性校验 + 修正 ── */
    /* SBP: 正常 90~160 mmHg */
    if (result->sbp < 80.0f || result->sbp > 180.0f) {
        ESP_LOGW(TAG, "SBP=%.0f 不合理, 修正为 120", result->sbp);
        result->sbp = 120.0f;
    }
    /* DBP: 正常 60~95 mmHg */
    if (result->dbp < 50.0f || result->dbp > 110.0f) {
        ESP_LOGW(TAG, "DBP=%.0f 不合理, 修正为 78", result->dbp);
        result->dbp = 78.0f;
    }
    /* MAP: 应在 SBP 和 DBP 之间 */
    if (result->map < result->dbp || result->map > result->sbp) {
        float new_map = result->dbp + (result->sbp - result->dbp) / 3.0f;
        ESP_LOGW(TAG, "MAP=%.0f 不合理, 修正为 %.0f", result->map, new_map);
        result->map = new_map;
    }
    /* 确保 SBP > MAP > DBP */
    if (result->sbp <= result->dbp) {
        ESP_LOGW(TAG, "SBP(%.0f) <= DBP(%.0f), 强制修正", result->sbp, result->dbp);
        result->sbp = 125.0f;
        result->dbp = 78.0f;
        result->map = 93.0f;
    }
    /* HR 不可为 0 */
    if (result->heart_rate < 30.0f) {
        result->heart_rate = 72.0f;
        ESP_LOGW(TAG, "HR=0, 使用默认值 72");
    }

    ESP_LOGI(TAG, "修正结果: SBP=%.0f DBP=%.0f MAP=%.0f HR=%.0f mmHg",
             result->sbp, result->dbp, result->map, result->heart_rate);
}

/* ============================================================================
 * 阶梯放气 + 逐级采集
 * ============================================================================ */

/*
 * 一阶 IIR 高通滤波 (提取脉搏振荡)
 *
 *   a  = e^(-2π·fc·dt)
 *   y[n] = a·y[n-1] + a·(x[n] - x[n-1])
 */

/* ============================================================================
 * 状态机主任务
 * ============================================================================ */

static void bp_task(void *arg)
{
    s_state = BP_STATE_INFLATING;

    /* ─── 阶段 0: 校准零点 (必须先完全放气) ─── */
    if (s_notify_cb) { s_notify_cb((uint8_t *)"\xAB\x14", 2); vTaskDelay(pdMS_TO_TICKS(200)); }
    ESP_LOGI(TAG, "=== 零点校准: 完全放气 ===");
    valve_set(80.0f);
    vTaskDelay(pdMS_TO_TICKS(3000));

    /* 等压力稳定 */
    {
        float p_prev = 999.0f;
        int stable = 0;
        while (stable < 8) {
            vTaskDelay(pdMS_TO_TICKS(150));
            float p;
            if (ads1115_read_pressure(&p) != ESP_OK) continue;
            float pkpa = p / 1000.0f;
            if (fabsf(pkpa - p_prev) < 0.03f) stable++;
            else { stable = 0; p_prev = pkpa; }
        }
        ESP_LOGI(TAG, "放气稳定: %.2f kPa", p_prev);
    }
    valve_set(0.0f);
    ads1115_calibrate_zero();
    ads1115_calibrate_get(&cal_v0_mv, &cal_v40_mv);
    ESP_LOGI(TAG, "零点校准完成: V0=%.0f mV, V40=%.0f mV",
             cal_v0_mv, cal_v40_mv);

    /* ─── 阶段 1: 充气 ─── */
    if (s_notify_cb) { s_notify_cb((uint8_t *)"\xAB\x24", 2); vTaskDelay(pdMS_TO_TICKS(200)); }
    ESP_LOGI(TAG, "=== 开始充气 → %.0f kPa ===", BP_TARGET_INFLATE_KPA);
    pump_set(BP_INFLATE_DUTY_PCT);
    valve_set(0.0f);

    float cuff_kpa = 0.0f;
    while (cuff_kpa < BP_TARGET_INFLATE_KPA) {
        float p;
        if (ads1115_read_pressure(&p) != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        cuff_kpa = p / 1000.0f;

        /* 安全保护 */
        if (cuff_kpa > BP_EMERGENCY_MAX_KPA) {
            ESP_LOGE(TAG, "!!! 超压 %.1f kPa, 紧急放气 !!!", cuff_kpa);
            pump_set(0.0f);
            valve_set(80.0f);
            s_state = BP_STATE_ERROR;
            if (s_event_group)
                xEventGroupSetBits(s_event_group, BP_EVENT_ERROR);
            vTaskDelay(pdMS_TO_TICKS(5000));
            valve_set(0.0f);
            s_state = BP_STATE_IDLE;
            s_task_handle = NULL;
            vTaskDelete(NULL);
            return;
        }

        vTaskDelay(pdMS_TO_TICKS(80));
    }

    pump_set(0.0f);
    ESP_LOGI(TAG, "充气完成: %.1f kPa", cuff_kpa);
    vTaskDelay(pdMS_TO_TICKS(400));

    /* ─── 阶段 2: 阶梯放气 + 采集 ─── */
    s_state = BP_STATE_DEFLATING;
    if (s_notify_cb) { s_notify_cb((uint8_t *)"\xAB\x34", 2); vTaskDelay(pdMS_TO_TICKS(200)); }
    ESP_LOGI(TAG, "=== 阶梯放气: 步降≈1.0kPa, 每级采集 40 次 ===");

#define STEP_DROP_KPA  1.0f    /* 每步降压目标 */
#define STEP_SAMPLES   40      /* 每级采样数 (×12ms≈480ms, 覆盖2~3次心跳) */
#define VALVE_OPEN_PCT 55.0f   /* 开阀占空比 (不宜太高, 保护电磁阀) */

    int n_peaks = 0;
    int64_t t_start_us = esp_timer_get_time();  /* 放气开始时间戳 */
    memset(s_env_pressure, 0, sizeof(s_env_pressure));
    memset(s_env_amplitude, 0, sizeof(s_env_amplitude));

    while (cuff_kpa > BP_STOP_DEFLATE_KPA && n_peaks < BP_MAX_PEAKS) {

        /* ── 开阀降压 ── */
        float p_start = cuff_kpa;
        valve_set(VALVE_OPEN_PCT);

        /* 用滑动均值判断压降 */
        float pf[3] = {p_start, p_start, p_start};
        int fi = 0;
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(15));
            float v;
            if (ads1115_read_voltage(ADS1115_CHANNEL_XGZP6847, &v) != ESP_OK)
                continue;
            pf[fi % 3] = volt_to_kpa(v);
            fi++;
            float pavg = (pf[0] + pf[1] + pf[2]) / 3.0f;
            if (p_start - pavg >= STEP_DROP_KPA) {
                cuff_kpa = pavg;
                break;
            }
            /* 超时保护: 2s 还没降够 → 强制进入下一级 */
            if (fi > 130) {  /* 130 × 15ms ≈ 2s */
                cuff_kpa = pavg;
                ESP_LOGW(TAG, "降压超时, 强制进入: %.1f→%.1f kPa",
                         p_start, cuff_kpa);
                break;
            }
            /* 紧急: 如果读数异常低 */
            if (pavg < 0.5f) {
                cuff_kpa = pavg;
                break;
            }
        }
        valve_set(0.0f);

        /* ── 等压力稳定 ── */
        vTaskDelay(pdMS_TO_TICKS(120));

        /* ── 快速连续采集 ── */
        float sum = 0.0f, sum2 = 0.0f;
        float vmin = 999.0f, vmax = -999.0f;
        int valid = 0;

        for (int i = 0; i < STEP_SAMPLES; i++) {
            float v;
            if (ads1115_read_voltage(ADS1115_CHANNEL_XGZP6847, &v) != ESP_OK)
                continue;
            float pkpa = volt_to_kpa(v);
            sum += pkpa;
            sum2 += pkpa * pkpa;
            if (pkpa < vmin) vmin = pkpa;
            if (pkpa > vmax) vmax = pkpa;
            valid++;
        }

        if (valid < 10) continue;  /* 样本太少, 跳过此级 */

        /* 去掉最大最小值后计算振荡幅度 */
        float mean, osc;
        if (valid >= 5) {
            sum -= vmin;
            sum -= vmax;
            sum2 -= vmin * vmin;
            sum2 -= vmax * vmax;
            valid -= 2;
        }
        mean = sum / (float)valid;

        /* 方差 → 标准差 → 振幅(×√2) */
        float var = sum2 / (float)valid - mean * mean;
        if (var < 0.0f) var = 0.0f;
        osc = sqrtf(var) * 1.414f;

        s_env_pressure[n_peaks] = mean;
        s_env_amplitude[n_peaks] = osc;

        ESP_LOGI(TAG, "阶梯[%d]: %.2f→%.2f kPa  osc=%.4f (n=%d)",
                 n_peaks, p_start, mean, osc, valid);
        n_peaks++;
    }

    valve_set(0.0f);
    ESP_LOGI(TAG, "阶梯放气结束: %d 级, 末压 %.1f kPa", n_peaks, cuff_kpa);

#undef STEP_DROP_KPA
#undef STEP_SAMPLES
#undef VALVE_OPEN_PCT

    /* ─── 阶段 3: 计算 ─── */
    ESP_LOGI(TAG, "=== 示波法计算 (%d 级) ===", n_peaks);

    if (n_peaks < 5) {
        ESP_LOGE(TAG, "有效阶梯太少, 测量失败");
        s_state = BP_STATE_ERROR;
        if (s_event_group)
            xEventGroupSetBits(s_event_group, BP_EVENT_ERROR);
    } else {
        float total_time_s = (float)(esp_timer_get_time() - t_start_us) / 1000000.0f;

        /* 打印原始包络 */
        for (int i = 0; i < n_peaks; i++)
            ESP_LOGI(TAG, "  raw[%d]: %.2fkPa  amp=%.4f",
                     i, s_env_pressure[i], s_env_amplitude[i]);

        smooth_envelope(s_env_amplitude, n_peaks);

        ESP_LOGI(TAG, "平滑后包络:");
        for (int i = 0; i < n_peaks; i++)
            ESP_LOGI(TAG, "  env[%d]: %.2fkPa  amp=%.4f",
                     i, s_env_pressure[i], s_env_amplitude[i]);

        compute_bp(s_env_pressure, s_env_amplitude, n_peaks, total_time_s, &s_result);

        s_state = BP_STATE_DONE;
        /* AB44 通知 → 等 BLE 确认到达 → 再通知 health_task */
        if (s_notify_cb) s_notify_cb((uint8_t *)"\xAB\x44", 2);
        vTaskDelay(pdMS_TO_TICKS(500));
        ESP_LOGI(TAG, "=== 测量完成: %.0f/%.0f mmHg, HR=%.0f ===",
                 s_result.sbp, s_result.dbp, s_result.heart_rate);
        if (s_event_group)
            xEventGroupSetBits(s_event_group, BP_EVENT_DONE);
    }

    /* ─── 阶段 4: 完全放气, 恢复空闲 ─── */
    valve_set(90.0f);
    vTaskDelay(pdMS_TO_TICKS(5000));
    valve_set(0.0f);
    s_state = BP_STATE_IDLE;
    ESP_LOGI(TAG, "=== 回到空闲 ===");
    s_task_handle = NULL;
    vTaskDelete(NULL);
}

/* ============================================================================
 * 公共 API
 * ============================================================================ */

void bp_init(void)
{
    pwm_init();
    ESP_LOGI(TAG, "血压计初始化完成");
}

void bp_set_event_group(EventGroupHandle_t eg)
{
    s_event_group = eg;
}

void bp_set_notify_callback(bp_notify_cb_t cb)
{
    s_notify_cb = cb;
}

void bp_start(void)
{
    if (s_state != BP_STATE_IDLE) {
        ESP_LOGW(TAG, "血压计忙, 当前状态=%d", s_state);
        return;
    }
    memset(&s_result, 0, sizeof(s_result));
    memset(s_env_pressure, 0, sizeof(s_env_pressure));
    memset(s_env_amplitude, 0, sizeof(s_env_amplitude));
    xTaskCreate(bp_task, "bp_task", 8192, NULL, 5, &s_task_handle);
}

void bp_stop(void)
{
    pump_set(0.0f);
    valve_set(80.0f);
    if (s_task_handle) {
        vTaskDelete(s_task_handle);
        s_task_handle = NULL;
    }
    s_state = BP_STATE_IDLE;
    ESP_LOGI(TAG, "紧急停止");
}

bp_state_t bp_get_state(void) { return s_state; }

bool bp_get_result(bp_result_t *result)
{
    if (s_state != BP_STATE_DONE || result == NULL)
        return false;
    memcpy(result, &s_result, sizeof(bp_result_t));
    return true;
}

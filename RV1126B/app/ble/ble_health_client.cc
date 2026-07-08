/*
 * ble_health_client.cc — RV1126B BLE 健康监测客户端实现
 *
 * 基于 BlueZ D-Bus API (libdbus-1) 实现:
 *   - 自动扫描 & 连接 ESP32 "ESP_SENSOR"
 *   - 发现 GATT 服务 (0xABF0) 及特征值 (0xABF2 通知, 0xABF3 写入)
 *   - 断线自动重连
 *   - 接收传感器数据通知 → 回调/打印
 *   - 提供 BA 组指令发送接口
 */

#include "ble_health_client.h"
#include <dbus/dbus.h>
#include <thread>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <map>
#include <set>
#include <algorithm>
#include "Debug.h"
/* ============================================================================
 * 16-bit UUID → 128-bit UUID 字符串
 * ============================================================================
 * BlueZ 内部使用 128-bit UUID, 格式: "0000XXXX-0000-1000-8000-00805f9b34fb"
 */
static std::string uuid16_to_128_str(uint16_t u16)
{
    char buf[64];
    snprintf(buf, sizeof(buf),
             "0000%04x-0000-1000-8000-00805f9b34fb", u16);
    return buf;
}

#define UUID_SVC           uuid16_to_128_str(0xABF0)
#define UUID_CHAR_NOTIFY   uuid16_to_128_str(0xABF2)
#define UUID_CHAR_COMMAND  uuid16_to_128_str(0xABF3)
#define TARGET_DEVICE_NAME "ESP_SENSOR"



/* ============================================================================
 * D-Bus 工具函数 (自由函数, 不访问私有成员)
 * ============================================================================ */

/* 同步调用 D-Bus 方法 */
static DBusMessage* dbus_call_method(DBusConnection* conn,
                                      const char* dest,
                                      const char* path,
                                      const char* iface,
                                      const char* method,
                                      int timeout_ms = 15000)
{
    DBusMessage* msg = dbus_message_new_method_call(dest, path, iface, method);
    if (!msg) return nullptr;

    DBusError err;
    dbus_error_init(&err);
    DBusMessage* reply = dbus_connection_send_with_reply_and_block(
        conn, msg, timeout_ms, &err);
    dbus_message_unref(msg);

    if (dbus_error_is_set(&err))
    {
        BLE_ERR("D-Bus 调用失败 %s.%s: %s", iface, method, err.message);
        dbus_error_free(&err);
        return nullptr;
    }
    return reply;
}

/* 调用 Properties.Set */
static bool dbus_set_property(DBusConnection* conn,
                               const char* path,
                               const char* iface,
                               const char* prop,
                               int type, const void* value)
{
    DBusMessage* msg = dbus_message_new_method_call(
        "org.bluez", path,
        "org.freedesktop.DBus.Properties", "Set");
    const char* iface_str = iface;
    const char* prop_str  = prop;
    DBusMessageIter iter, var;
    dbus_message_iter_init_append(msg, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &iface_str);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &prop_str);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT,
                                      dbus_message_type_to_string(type), &var);
    dbus_message_iter_append_basic(&var, type, value);
    dbus_message_iter_close_container(&iter, &var);
    {
        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(
            conn, msg, 5000, &err);
        dbus_message_unref(msg);
        if (dbus_error_is_set(&err))
        {
            BLE_ERR("Properties.Set 失败: %s", err.message);
            dbus_error_free(&err);
            return false;
        }
        if (reply) { dbus_message_unref(reply); return true; }
    }
    return false;
}

/* 从 Variant 中读取 string */
static std::string variant_get_string(DBusMessageIter* var_iter)
{
    DBusMessageIter sub;
    dbus_message_iter_recurse(var_iter, &sub);
    if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_STRING)
    {
        const char* s = nullptr;
        dbus_message_iter_get_basic(&sub, &s);
        return s ? s : "";
    }
    return "";
}

/* ============================================================================
 * 数据结构 (用于解析 GetManagedObjects)
 * ============================================================================ */

struct GattCharInfo {
    std::string path;
    std::string uuid;
    std::string svc_path;
    std::string dev_path;
    std::vector<std::string> flags;
};

struct GattServiceInfo {
    std::string path;
    std::string uuid;
    std::string dev_path;
};

struct DeviceInfo {
    std::string path;
    std::string name;
    std::string address;
    bool connected = false;
    bool services_resolved = false;
};

/* 解析 GetManagedObjects 回复 */
static void parse_managed_objects(DBusMessage* reply,
                                   std::map<std::string, DeviceInfo>& devices,
                                   std::map<std::string, GattServiceInfo>& services,
                                   std::map<std::string, GattCharInfo>& chars)
{
    DBusMessageIter root, arr;
    if (!dbus_message_iter_init(reply, &root)) return;
    if (dbus_message_iter_get_arg_type(&root) != DBUS_TYPE_ARRAY) return;
    dbus_message_iter_recurse(&root, &arr);

    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY)
    {
        DBusMessageIter entry, iface_arr;
        dbus_message_iter_recurse(&arr, &entry);

        const char* obj_path = nullptr;
        dbus_message_iter_get_basic(&entry, &obj_path);
        dbus_message_iter_next(&entry);
        dbus_message_iter_recurse(&entry, &iface_arr);

        std::string path(obj_path ? obj_path : "");

        while (dbus_message_iter_get_arg_type(&iface_arr) == DBUS_TYPE_DICT_ENTRY)
        {
            DBusMessageIter iface_entry, props_arr;
            dbus_message_iter_recurse(&iface_arr, &iface_entry);

            const char* iface_name = nullptr;
            dbus_message_iter_get_basic(&iface_entry, &iface_name);
            dbus_message_iter_next(&iface_entry);
            dbus_message_iter_recurse(&iface_entry, &props_arr);

            std::string iface(iface_name ? iface_name : "");

            std::map<std::string, std::string> props;
            std::vector<std::string> flags;
            bool connected = false, resolved = false;

            while (dbus_message_iter_get_arg_type(&props_arr) == DBUS_TYPE_DICT_ENTRY)
            {
                DBusMessageIter prop_entry, prop_val;
                dbus_message_iter_recurse(&props_arr, &prop_entry);

                const char* key = nullptr;
                dbus_message_iter_get_basic(&prop_entry, &key);
                dbus_message_iter_next(&prop_entry);
                dbus_message_iter_recurse(&prop_entry, &prop_val);

                std::string k(key ? key : "");

                int arg_type = dbus_message_iter_get_arg_type(&prop_val);
                if (arg_type == DBUS_TYPE_STRING)
                {
                    const char* v = nullptr;
                    dbus_message_iter_get_basic(&prop_val, &v);
                    if (v) props[k] = v;
                }
                else if (arg_type == DBUS_TYPE_BOOLEAN)
                {
                    dbus_bool_t v = FALSE;
                    dbus_message_iter_get_basic(&prop_val, &v);
                    props[k] = v ? "true" : "false";
                    if (k == "Connected") connected = v;
                    if (k == "ServicesResolved") resolved = v;
                }
                else if (arg_type == DBUS_TYPE_ARRAY)
                {
                    DBusMessageIter arr;
                    dbus_message_iter_recurse(&prop_val, &arr);
                    /* check if it's a string array (flags) or byte array (value) */
                    int elem_type = dbus_message_iter_get_arg_type(&arr);
                    if (elem_type == DBUS_TYPE_STRING)
                    {
                        while (elem_type == DBUS_TYPE_STRING)
                        {
                            const char* f = nullptr;
                            dbus_message_iter_get_basic(&arr, &f);
                            if (f) flags.push_back(f);
                            dbus_message_iter_next(&arr);
                            elem_type = dbus_message_iter_get_arg_type(&arr);
                        }
                    }
                    else
                    {
                        /* byte array or other — store as hex string */
                        std::string hex;
                        while (elem_type == DBUS_TYPE_BYTE)
                        {
                            uint8_t b;
                            dbus_message_iter_get_basic(&arr, &b);
                            char h[4];
                            snprintf(h, sizeof(h), "%02x", b);
                            hex += h;
                            dbus_message_iter_next(&arr);
                            elem_type = dbus_message_iter_get_arg_type(&arr);
                        }
                        props[k] = hex;
                    }
                }

                dbus_message_iter_next(&props_arr);
            }

            if (iface == "org.bluez.Device1")
            {
                DeviceInfo dev;
                dev.path = path;
                dev.name = props.count("Name") ? props["Name"] : props["Alias"];
                dev.address = props.count("Address") ? props["Address"] : "";
                dev.connected = connected;
                dev.services_resolved = resolved;
                devices[path] = dev;
            }
            else if (iface == "org.bluez.GattService1")
            {
                GattServiceInfo svc;
                svc.path = path;
                svc.uuid = props.count("UUID") ? props["UUID"] : "";
                svc.dev_path = path.substr(0, path.find("/service"));
                services[path] = svc;
            }
            else if (iface == "org.bluez.GattCharacteristic1")
            {
                GattCharInfo ch;
                ch.path = path;
                ch.uuid = props.count("UUID") ? props["UUID"] : "";
                ch.flags = flags;
                size_t pos = path.find("/char");
                ch.svc_path = (pos != std::string::npos) ? path.substr(0, pos) : "";
                ch.dev_path = ch.svc_path.substr(0, ch.svc_path.find("/service"));
                chars[path] = ch;
            }

            dbus_message_iter_next(&iface_arr);
        }
        dbus_message_iter_next(&arr);
    }
}

static const char* ble_state_str(BleState s)
{
    switch (s) {
    case BleState::IDLE:         return "IDLE";
    case BleState::SCANNING:     return "SCANNING";
    case BleState::CONNECTING:   return "CONNECTING";
    case BleState::DISCOVERING:  return "DISCOVERING";
    case BleState::READY:        return "READY";
    case BleState::DISCONNECTED: return "DISCONNECTED";
    }
    return "?";
}

/* ============================================================================
 * BleHealthClient::Impl — 内部实现细节
 * ============================================================================ */

struct BleHealthClient::Impl {
    DBusConnection* conn = nullptr;
    std::string adapter_path = "/org/bluez/hci0";
    std::string device_path;
    std::string char_notify_path;
    std::string char_command_path;

    /* ── D-Bus 初始化 ── */
    bool init_dbus()
    {
        DBusError err;
        dbus_error_init(&err);

        conn = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
        if (dbus_error_is_set(&err))
        {
            BLE_ERR("无法连接系统 D-Bus: %s", err.message);
            dbus_error_free(&err);
            return false;
        }
        if (!conn) { BLE_ERR("dbus_bus_get 返回 NULL"); return false; }

        const char* match_rule =
            "type='signal',"
            "interface='org.freedesktop.DBus.Properties',"
            "member='PropertiesChanged',"
            "sender='org.bluez'";
        dbus_bus_add_match(conn, match_rule, &err);
        if (dbus_error_is_set(&err))
        {
            BLE_WARN("添加匹配规则失败: %s", err.message);
            dbus_error_free(&err);
        }
        dbus_connection_flush(conn);
        return true;
    }

    ~Impl()
    {
        if (conn) { dbus_connection_unref(conn); conn = nullptr; }
    }

    /* ── 获取默认适配器 ── */
    bool find_adapter()
    {
        /* 先检查 BlueZ 服务是否可达 */
        DBusMessage* ping = dbus_message_new_method_call(
            "org.freedesktop.DBus", "/",
            "org.freedesktop.DBus", "GetNameOwner");
        const char* name = "org.bluez";
        dbus_message_append_args(ping, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
        DBusMessage* ping_reply = dbus_connection_send_with_reply_and_block(
            conn, ping, 3000, nullptr);
        dbus_message_unref(ping);
        if (!ping_reply)
        {
            BLE_ERR("BlueZ 服务 (org.bluez) 未运行! 请确认 bluetoothd 已启动");
            return false;
        }
        dbus_message_unref(ping_reply);
        BLE_LOG("BlueZ 服务已就绪");

        DBusMessage* reply = dbus_call_method(
            conn, "org.bluez", "/",
            "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
        if (!reply) { BLE_ERR("GetManagedObjects 失败"); return false; }

        DBusMessageIter root, arr;
        bool found = false;
        std::string all_paths;

        if (dbus_message_iter_init(reply, &root) &&
            dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY)
        {
            /* 外层是 ARRAY, recurse 进入后再遍历 DICT_ENTRY */
            dbus_message_iter_recurse(&root, &arr);

            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY)
            {
                DBusMessageIter entry;
                dbus_message_iter_recurse(&arr, &entry);
                const char* p = nullptr;
                dbus_message_iter_get_basic(&entry, &p);
                if (p)
                {
                    all_paths += std::string("  ") + p + "\n";

                    if (strstr(p, "/hci") && !strstr(p, "/dev_") && !strstr(p, "/service"))
                    {
                        adapter_path = p;
                        found = true;
                    }
                }
                dbus_message_iter_next(&arr);
            }
        }
        dbus_message_unref(reply);

        if (!all_paths.empty())
            BLE_LOG("BlueZ 对象: %zu 个", std::count(all_paths.begin(), all_paths.end(), '\n') + 1);

        if (found)
            BLE_LOG("适配器: %s", adapter_path.c_str());
        else
            BLE_ERR("未找到蓝牙适配器 (hci), 请检查硬件/驱动");

        return found;
    }

    /* ── 启动/停止扫描 ── */
    bool start_scan()
    {
        /* 设置 LE 过滤器 */
        DBusMessage* msg = dbus_message_new_method_call(
            "org.bluez", adapter_path.c_str(),
            "org.bluez.Adapter1", "SetDiscoveryFilter");
        DBusMessageIter iter, dict;
        dbus_message_iter_init_append(msg, &iter);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
        {
            DBusMessageIter entry, var;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
            const char* key = "Transport";
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
            const char* val = "le";
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT,
                                              DBUS_TYPE_STRING_AS_STRING, &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
            dbus_message_iter_close_container(&entry, &var);
            dbus_message_iter_close_container(&dict, &entry);
        }
        dbus_message_iter_close_container(&iter, &dict);
        {
            DBusError err; dbus_error_init(&err);
            DBusMessage* reply = dbus_connection_send_with_reply_and_block(
                conn, msg, 10000, &err);
            dbus_message_unref(msg);
            if (dbus_error_is_set(&err)) { BLE_WARN("SetDiscoveryFilter: %s", err.message); dbus_error_free(&err); }
            else if (reply) { dbus_message_unref(reply); }
        }

        /* 启动扫描 */
        DBusMessage* reply = dbus_call_method(conn, "org.bluez", adapter_path.c_str(),
                                  "org.bluez.Adapter1", "StartDiscovery");
        if (!reply) { BLE_ERR("StartDiscovery 失败"); return false; }
        dbus_message_unref(reply);
        BLE_LOG("开始扫描...");
        return true;
    }

    void stop_scan()
    {
        DBusMessage* reply = dbus_call_method(
            conn, "org.bluez", adapter_path.c_str(),
            "org.bluez.Adapter1", "StopDiscovery");
        if (reply) dbus_message_unref(reply);
    }

    /* ── 轮询查找目标设备 ── */
    std::string wait_for_device(int timeout_seconds)
    {
        auto deadline = std::chrono::steady_clock::now()
                        + std::chrono::seconds(timeout_seconds);

        while (std::chrono::steady_clock::now() < deadline)
        {
            DBusMessage* reply = dbus_call_method(
                conn, "org.bluez", "/",
                "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", 5000);
            if (!reply) {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }

            std::map<std::string, DeviceInfo> devices;
            std::map<std::string, GattServiceInfo> services;
            std::map<std::string, GattCharInfo> chars;
            parse_managed_objects(reply, devices, services, chars);
            dbus_message_unref(reply);

            for (auto& kv : devices)
            {
                if (kv.second.name.find(TARGET_DEVICE_NAME) != std::string::npos)
                {
                    BLE_LOG("发现目标设备: %s (%s)",
                             kv.second.name.c_str(), kv.second.address.c_str());
                    return kv.first;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        return "";
    }

    /* ── 连接设备 ── */
    bool connect_device(const std::string& dev_path)
    {
        BLE_LOG("正在连接: %s ...", dev_path.c_str());
        DBusMessage* reply = dbus_call_method(
            conn, "org.bluez", dev_path.c_str(),
            "org.bluez.Device1", "Connect", 20000);

        if (!reply)
        {
            /* 可能已连接 */
            reply = dbus_call_method(
                conn, "org.bluez", dev_path.c_str(),
                "org.freedesktop.DBus.Properties", "Get");
            if (!reply) return false;

            /* 检查 Connected 属性 (boolean) */
            DBusMessageIter iter, sub;
            dbus_bool_t already = FALSE;
            if (dbus_message_iter_init(reply, &iter) &&
                dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT)
            {
                dbus_message_iter_recurse(&iter, &sub);
                if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_BOOLEAN)
                    dbus_message_iter_get_basic(&sub, &already);
            }
            dbus_message_unref(reply);
            if (already) { BLE_LOG("设备已连接"); return true; }
            return false;
        }
        dbus_message_unref(reply);
        BLE_LOG("连接成功");
        return true;
    }

    /* ── 断开连接 ── */
    void disconnect()
    {
        if (device_path.empty()) return;
        DBusMessage* reply = dbus_call_method(
            conn, "org.bluez", device_path.c_str(),
            "org.bluez.Device1", "Disconnect", 5000);
        if (reply) dbus_message_unref(reply);
        BLE_LOG("已断开: %s", device_path.c_str());
        device_path.clear();
        char_notify_path.clear();
        char_command_path.clear();
    }

    /* ── 检查连接是否存活 ── */
    bool connection_alive()
    {
        if (device_path.empty()) return false;

        DBusMessage* msg = dbus_message_new_method_call(
            "org.bluez", device_path.c_str(),
            "org.freedesktop.DBus.Properties", "Get");
        const char* iface = "org.bluez.Device1";
        const char* prop  = "Connected";
        dbus_message_append_args(msg,
                                  DBUS_TYPE_STRING, &iface,
                                  DBUS_TYPE_STRING, &prop,
                                  DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(
            conn, msg, 3000, &err);
        dbus_message_unref(msg);
        if (!reply)
        {
            BLE_WARN("connection_alive: D-Bus 调用失败: %s", err.message);
            dbus_error_free(&err);
            return false;
        }

        DBusMessageIter iter, sub;
        dbus_bool_t connected = FALSE;
        if (dbus_message_iter_init(reply, &iter) &&
            dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT)
        {
            dbus_message_iter_recurse(&iter, &sub);
            if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_BOOLEAN)
                dbus_message_iter_get_basic(&sub, &connected);
        }
        dbus_message_unref(reply);
        return connected;
    }

    /* ── GATT 服务发现 ── */
    bool discover_gatt()
    {
        auto deadline = std::chrono::steady_clock::now()
                        + std::chrono::seconds(10);

        while (std::chrono::steady_clock::now() < deadline)
        {
            DBusMessage* reply = dbus_call_method(
                conn, "org.bluez", "/",
                "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", 5000);
            if (!reply) continue;

            std::map<std::string, DeviceInfo> devices;
            std::map<std::string, GattServiceInfo> services;
            std::map<std::string, GattCharInfo> chars;
            parse_managed_objects(reply, devices, services, chars);
            dbus_message_unref(reply);

            for (auto& kv : devices)
            {
                const auto& dev = kv.second;
                if (!dev.connected || !dev.services_resolved) continue;
                if (dev.name.find(TARGET_DEVICE_NAME) == std::string::npos) continue;

                device_path = kv.first;
                BLE_LOG("服务已解析: %s", device_path.c_str());

                for (auto& ck : chars)
                {
                    if (ck.second.dev_path != device_path) continue;
                    if (ck.second.uuid == UUID_CHAR_NOTIFY)
                    {
                        char_notify_path = ck.first;
                        BLE_LOG("找到通知特征值: %s", ck.first.c_str());
                    }
                    else if (ck.second.uuid == UUID_CHAR_COMMAND)
                    {
                        char_command_path = ck.first;
                        BLE_LOG("找到命令特征值: %s", ck.first.c_str());
                    }
                }

                if (!char_notify_path.empty() && !char_command_path.empty())
                {
                    BLE_LOG("GATT 发现完成");
                    return true;
                }
                BLE_WARN("目标特征值缺失");
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        BLE_ERR("GATT 发现超时");
        return false;
    }

    /* ── 启用通知 ── */
    bool enable_notifications()
    {
        if (char_notify_path.empty()) { BLE_ERR("通知路径为空"); return false; }
        DBusMessage* reply = dbus_call_method(
            conn, "org.bluez", char_notify_path.c_str(),
            "org.bluez.GattCharacteristic1", "StartNotify", 10000);
        if (!reply) { BLE_ERR("StartNotify 失败"); return false; }
        dbus_message_unref(reply);
        BLE_LOG("通知已启用");
        return true;
    }

    /* ── 写命令 ── */
    bool write_command(uint16_t cmd, const uint8_t* extra, size_t extra_len)
    {
        if (char_command_path.empty()) { BLE_ERR("命令路径为空"); return false; }

        uint8_t buf[20];
        size_t len = 2;
        buf[0] = (uint8_t)((cmd >> 8) & 0xFF);
        buf[1] = (uint8_t)(cmd & 0xFF);
        if (extra && extra_len > 0 && len + extra_len <= sizeof(buf))
        {
            memcpy(buf + len, extra, extra_len);
            len += extra_len;
        }

        DBusMessage* msg = dbus_message_new_method_call(
            "org.bluez", char_command_path.c_str(),
            "org.bluez.GattCharacteristic1", "WriteValue");

        DBusMessageIter iter, byte_arr, opt_dict;
        dbus_message_iter_init_append(msg, &iter);

        /* byte array */
        DBusMessageIter byte_iter;
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "y", &byte_arr);
        for (size_t i = 0; i < len; i++)
            dbus_message_iter_append_basic(&byte_arr, DBUS_TYPE_BYTE, &buf[i]);
        dbus_message_iter_close_container(&iter, &byte_arr);

        /* options: {"type": "command"} — ESP32 使用 WRITE_NR */
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &opt_dict);
        {
            DBusMessageIter entry, var;
            dbus_message_iter_open_container(&opt_dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
            const char* ok = "type", *ov = "command";
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &ok);
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT,
                                              DBUS_TYPE_STRING_AS_STRING, &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &ov);
            dbus_message_iter_close_container(&entry, &var);
            dbus_message_iter_close_container(&opt_dict, &entry);
        }
        dbus_message_iter_close_container(&iter, &opt_dict);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(
            conn, msg, 5000, nullptr);
        dbus_message_unref(msg);
        if (!reply) { BLE_ERR("WriteValue 0x%04X 失败", cmd); return false; }
        dbus_message_unref(reply);
        BLE_LOG("→ 发送: 0x%04X (%zu bytes)", cmd, len);
        return true;
    }
};

/* ============================================================================
 * 单例 & 构造/析构
 * ============================================================================ */

BleHealthClient& BleHealthClient::instance()
{
    static BleHealthClient inst;
    return inst;
}

BleHealthClient::BleHealthClient()  : impl_(new Impl) {}
BleHealthClient::~BleHealthClient() { stop(); delete impl_; }

/* ============================================================================
 * 公开接口
 * ============================================================================ */

BleState BleHealthClient::state() const     { return state_.load(); }
bool BleHealthClient::is_ready() const       { return ready_.load(); }
bool BleHealthClient::is_connected() const   { return state_.load() == BleState::READY; }

void BleHealthClient::set_data_callback(DataCallback cb)
{
    std::lock_guard<std::mutex> lk(cb_mutex_);
    data_cb_ = std::move(cb);
}

void BleHealthClient::set_state_callback(StateCallback cb)
{
    std::lock_guard<std::mutex> lk(cb_mutex_);
    state_cb_ = std::move(cb);
}

void BleHealthClient::set_resp_callback(RespCallback cb)
{
    std::lock_guard<std::mutex> lk(cb_mutex_);
    resp_cb_ = std::move(cb);
}

/* ============================================================================
 * 状态切换 (成员函数)
 * ============================================================================ */

void BleHealthClient::change_state(BleState s)
{
    BleState old = state_.exchange(s);
    ready_.store(s == BleState::READY);
    if (old != s)
    {
        BLE_LOG("状态: %s → %s", ble_state_str(old), ble_state_str(s));
        std::lock_guard<std::mutex> lk(cb_mutex_);
        if (state_cb_) state_cb_(s);
    }
}

/* ============================================================================
 * 处理 PropertiesChanged 信号 (成员函数)
 * ============================================================================ */

void BleHealthClient::on_properties_changed(DBusMessage* signal)
{
    const char* iface = nullptr;
    DBusMessageIter iter;
    if (!dbus_message_iter_init(signal, &iter)) return;
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) return;
    dbus_message_iter_get_basic(&iter, &iface);
    if (!iface || strcmp(iface, "org.bluez.GattCharacteristic1") != 0) return;

    const char* sig_path = dbus_message_get_path(signal);
    if (!sig_path || impl_->char_notify_path.empty()) return;
    if (impl_->char_notify_path != sig_path) return;

    dbus_message_iter_next(&iter);
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return;

    DBusMessageIter props;
    dbus_message_iter_recurse(&iter, &props);

    while (dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY)
    {
        DBusMessageIter entry, val;
        dbus_message_iter_recurse(&props, &entry);

        const char* key = nullptr;
        dbus_message_iter_get_basic(&entry, &key);
        dbus_message_iter_next(&entry);
        dbus_message_iter_recurse(&entry, &val);

        if (key && strcmp(key, "Value") == 0 &&
            dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_ARRAY)
        {
            DBusMessageIter arr;
            dbus_message_iter_recurse(&val, &arr);
            std::string data;
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_BYTE)
            {
                uint8_t b;
                dbus_message_iter_get_basic(&arr, &b);
                data += (char)b;
                dbus_message_iter_next(&arr);
            }
            if (!data.empty())
            {
                printf("[BLE] ← %s\n", data.c_str());

                /* 检测应答码: 数据以 0xAB 开头的 2 字节 */
                if (data.size() >= 2)
                {
                    uint16_t resp = ((uint8_t)data[0] << 8) | (uint8_t)data[1];
                    if ((resp >= 0xAB01 && resp <= 0xAB06) ||
                        resp == 0xAB14 || resp == 0xAB24 ||
                        resp == 0xAB34 || resp == 0xAB44)
                    {
                        printf("[BLE] ← 应答: 0x%04X\n", resp);
                        std::lock_guard<std::mutex> lk(cb_mutex_);
                        if (resp_cb_) resp_cb_(resp);
                        return;
                    }
                }

                std::lock_guard<std::mutex> lk(cb_mutex_);
                if (data_cb_) data_cb_(data);
            }
        }
        dbus_message_iter_next(&props);
    }
}

/* ============================================================================
 * 发送命令 (内部)
 * ============================================================================ */

void BleHealthClient::send_cmd_internal(uint16_t cmd,
                                         const uint8_t* extra, size_t extra_len)
{
    if (!is_ready())
    {
        std::lock_guard<std::mutex> lk(cmd_mutex_);
        if (pending_cmds_.size() < 32)
        {
            PendingCmd pc;
            pc.cmd = cmd;
            if (extra && extra_len > 0)
                pc.extra.assign(extra, extra + extra_len);
            pending_cmds_.push_back(pc);
            BLE_LOG("命令 0x%04X 已入队 (未就绪)", cmd);
        }
        else { BLE_WARN("队列满, 丢弃 0x%04X", cmd); }
        return;
    }
    impl_->write_command(cmd, extra, extra_len);
}

bool BleHealthClient::send_command(uint16_t cmd,
                                    const uint8_t* data, size_t len)
{
    send_cmd_internal(cmd, data, len);
    return true;
}

void BleHealthClient::cmd_start_collect()  { send_cmd_internal((uint16_t)BleCmd::START_COLLECT); }
void BleHealthClient::cmd_stop_collect()   { send_cmd_internal((uint16_t)BleCmd::STOP_COLLECT); }
void BleHealthClient::cmd_ambient_once()   { send_cmd_internal((uint16_t)BleCmd::AMBIENT_ONCE); }
void BleHealthClient::cmd_bp_measure()     { send_cmd_internal((uint16_t)BleCmd::BP_MEASURE); }
void BleHealthClient::cmd_batt_voltage()   { send_cmd_internal((uint16_t)BleCmd::BATT_VOLTAGE); }
void BleHealthClient::cmd_stop_bp_measure(){ send_cmd_internal((uint16_t)BleCmd::STOP_BP_MEASURE); }

/* ============================================================================
 * 处理积压命令 (成员函数)
 * ============================================================================ */

void BleHealthClient::flush_pending_commands()
{
    std::lock_guard<std::mutex> lk(cmd_mutex_);
    for (auto& pc : pending_cmds_)
        impl_->write_command(pc.cmd, pc.extra.data(), pc.extra.size());
    pending_cmds_.clear();
}

/* ============================================================================
 * 主循环
 * ============================================================================ */

void BleHealthClient::run()
{
    BLE_LOG("BLE 线程启动");

    /* D-Bus 必须初始化成功才能继续 */
    while (running_.load() && !impl_->init_dbus())
    {
        BLE_ERR("D-Bus 初始化失败, 5s 后重试...");
        for (int i = 0; i < 5 && running_.load(); i++)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    if (!running_.load()) return;

    int reconnect_delay = 1;

    while (running_.load())
    {
        switch (state_.load())
        {
        case BleState::IDLE:
        case BleState::DISCONNECTED:
        {
            /* 需要连接时才检查适配器 */
            if (!impl_->find_adapter())
            {
                BLE_WARN("未找到蓝牙适配器, 10s 后重试...");
                for (int i = 0; i < 10 && running_.load(); i++)
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                break;
            }

            if (state_.load() == BleState::DISCONNECTED)
            {
                BLE_LOG("等待 %ds 重连...", reconnect_delay);
                for (int i = 0; i < reconnect_delay && running_.load(); i++)
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                if (!running_.load()) break;
                reconnect_delay = std::min(reconnect_delay * 2, 30);
            }

            impl_->device_path.clear();
            impl_->char_notify_path.clear();
            impl_->char_command_path.clear();

            if (!impl_->start_scan())
            {
                BLE_WARN("启动扫描失败, 稍后重试");
                change_state(BleState::DISCONNECTED);
                break;
            }
            change_state(BleState::SCANNING);
            break;
        }

        case BleState::SCANNING:
        {
            std::string dev = impl_->wait_for_device(30);
            if (!running_.load()) break;
            impl_->stop_scan();

            if (dev.empty())
            {
                BLE_WARN("未发现 " TARGET_DEVICE_NAME);
                change_state(BleState::DISCONNECTED);
                break;
            }

            change_state(BleState::CONNECTING);
            if (impl_->connect_device(dev))
            {
                reconnect_delay = 1;
                change_state(BleState::DISCOVERING);
            }
            else
            {
                BLE_ERR("连接失败");
                change_state(BleState::DISCONNECTED);
            }
            break;
        }

        case BleState::DISCOVERING:
        {
            if (impl_->discover_gatt())
            {
                if (impl_->enable_notifications())
                {
                    flush_pending_commands();
                    change_state(BleState::READY);
                    BLE_LOG("✓ 就绪! 等待数据...");
                }
                else
                {
                    impl_->disconnect();
                    change_state(BleState::DISCONNECTED);
                }
            }
            else
            {
                impl_->disconnect();
                change_state(BleState::DISCONNECTED);
            }
            break;
        }

        case BleState::READY:
        {
            flush_pending_commands();

            for (int i = 0; i < 100 && running_.load(); i++)
            {
                dbus_connection_read_write(impl_->conn, 0);
                DBusMessage* signal = dbus_connection_pop_message(impl_->conn);
                while (signal)
                {
                    if (dbus_message_is_signal(signal,
                                                "org.freedesktop.DBus.Properties",
                                                "PropertiesChanged"))
                    {
                        on_properties_changed(signal);
                    }
                    dbus_message_unref(signal);
                    signal = dbus_connection_pop_message(impl_->conn);
                }

                if (i > 10 && i % 10 == 0 && !impl_->connection_alive())
                {
                    BLE_WARN("连接断开");
                    change_state(BleState::DISCONNECTED);
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            break;
        }

        default:
            break;
        }
    }

    impl_->stop_scan();
    impl_->disconnect();
    BLE_LOG("BLE 线程退出");
}

/* ============================================================================
 * start / stop
 * ============================================================================ */

void BleHealthClient::start()
{
    if (running_.load()) return;
    running_.store(true);
    change_state(BleState::IDLE);
    std::thread(&BleHealthClient::run, this).detach();
}

void BleHealthClient::stop()
{
    running_.store(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
}

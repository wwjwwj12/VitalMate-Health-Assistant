import tkinter as tk
from PIL import Image, ImageTk, ImageSequence
import os
import sys
import random
import math
import winreg
import socket
import threading
import json
import queue
from datetime import datetime

# ==================== 路径配置 ====================
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
GIF_DIR = os.path.join(SCRIPT_DIR, "gif2")

# ==================== 参数配置 ====================
TARGET_SIZE = 280
MOUSE_POLL_MS = 350
TOUCH_DIST = 80
NEAR_DIST = 200
REACTION_COOLDOWN_MS = 8000
AUTO_START_KEY = "DesktopPet"
EDGE_MARGIN = 60                 # 边缘活动空间（像素）
POPUP_AUTO_DISMISS_MS = 30000
AUTO_RETURN_DELAY_MS = 4000
PET_PORT = 9527                 # 网络通信端口（设备通过同 WiFi 连接）

WORK_INDICATOR_SIZE = 54       # 工作模式缩进图标的直径
WORK_EXPAND_DIST = 180         # 鼠标靠近多少像素展开
WORK_COLLAPSE_DELAY_MS = 3500  # 鼠标离开后多久收回
WORK_DRAG_MAX_EDGE_DIST = 120  # 拖动时允许离边缘的最大距离

# ==================== 动画情绪分类 ====================
GIF_CATEGORY = {
    "摇摆":       "idle",
    "奔跑":       "excited",
    "工作":       "working",
    "爱心":       "idle",
    "哭泣":       "idle",
    "开心到跳起": "excited",
    "洗澡":       "working",
    "开心到跳起2": "excited",
    "哼歌":       "idle",
    "期待":       "idle",
    "震惊":       "surprised",
    "调皮":       "idle",
    "警觉":       "surprised",
    "翻滚":       "excited",
    "刷牙":       "working",
    "扒屏幕":     "attention",
}

# ==================== 模式定义 ====================
MODE_FREE = "free"
MODE_COMPANION = "companion"
MODE_WORK = "work"

MODE_LABELS = {
    MODE_FREE:      "🌐 自由活动",
    MODE_COMPANION: "🏠 陪伴模式",
    MODE_WORK:      "💼 工作模式",
}


class NetworkServer:
    """TCP 服务器：接收桌面健康助手设备的指令，双向通信"""

    def __init__(self, port, on_message):
        self.port = port
        self._on_message = on_message  # 回调在 UI 线程执行
        self._server = None
        self._client = None
        self._running = False
        self._send_queue = queue.Queue()
        self._thread = None

    def start(self):
        """启动服务器（后台线程）"""
        self._running = True
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self):
        """停止服务器"""
        self._running = False
        try:
            s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            s.settimeout(0.3)
            s.connect(('127.0.0.1', self.port))
            s.close()
        except Exception:
            pass
        if self._thread:
            self._thread.join(timeout=1)

    def send(self, msg_dict):
        """发送消息给已连接的设备（非阻塞，线程安全）"""
        self._send_queue.put(msg_dict)

    def _run(self):
        self._server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._server.bind(('0.0.0.0', self.port))
        self._server.listen(1)
        self._server.settimeout(1.0)

        while self._running:
            try:
                self._client, addr = self._server.accept()
                print(f"[网络] 设备已连接: {addr[0]}:{addr[1]}")
                self._handle_client()
            except socket.timeout:
                continue
            except Exception as e:
                if self._running:
                    print(f"[网络] accept 错误: {e}")

        self._close_all()

    def _handle_client(self):
        self._client.settimeout(0.5)
        buffer = b""

        while self._running and self._client:
            # --- 接收 ---
            try:
                data = self._client.recv(4096)
                if not data:
                    break
                buffer += data
                # 按换行符分割 JSON 消息
                while b'\n' in buffer:
                    line, buffer = buffer.split(b'\n', 1)
                    if line.strip():
                        try:
                            msg = json.loads(line.decode('utf-8'))
                            print(f"[网络] 收到: {msg}")
                            self._on_message(msg)
                        except json.JSONDecodeError:
                            print(f"[网络] 无效 JSON: {line}")
            except socket.timeout:
                pass
            except Exception as e:
                print(f"[网络] 接收错误: {e}")
                break

            # --- 发送 ---
            try:
                while True:
                    msg = self._send_queue.get_nowait()
                    data = json.dumps(msg, ensure_ascii=False).encode('utf-8') + b'\n'
                    self._client.sendall(data)
                    print(f"[网络] 发送: {msg}")
            except queue.Empty:
                pass

        self._client = None
        print("[网络] 设备已断开")

    def _close_all(self):
        for sock in (self._client, self._server):
            if sock:
                try:
                    sock.close()
                except Exception:
                    pass
        self._client = None
        self._server = None


class DogPet:
    """桌面宠物——三模式 + 智能互动 + 喝水提醒 + 设备通信"""

    def __init__(self):
        # --- 加载 GIF ---
        self.all_gifs = []
        self.gif_by_name = {}
        for f in os.listdir(GIF_DIR):
            if f.lower().endswith('.gif'):
                path = os.path.join(GIF_DIR, f)
                name = os.path.splitext(f)[0]
                category = GIF_CATEGORY.get(name, "idle")
                data = {"path": path, "name": name, "category": category}
                self.all_gifs.append(data)
                self.gif_by_name[name] = data

        if not self.all_gifs:
            print(f"错误：{GIF_DIR} 目录中没有找到 GIF 文件")
            sys.exit(1)

        # --- 模式 ---
        self.current_mode = MODE_COMPANION

        # --- 动画状态 ---
        self.current_gif = None
        self.current_state = "idle"
        self.frames = []
        self.delays = []
        self.current_frame = 0

        # --- 交互状态 ---
        self.mouse_distance = 9999
        self.last_reaction_time = 0
        self.behavior_timer = None
        self.wander_timer = None
        self.auto_return_timer = None

        # 提醒
        self.is_performing = False
        self.saved_x = 0
        self.saved_y = 0
        self.water_popup = None
        self.popup_dismiss_timer = None

        # 拖动
        self._drag_offset_x = 0
        self._drag_offset_y = 0
        self.dragging = False
        self._last_drag_time = 0
        self._out_of_edge_since = 0  # 离开边缘区的时间戳

        # 工作模式
        self._work_expanded = False
        self._work_collapse_timer = None
        self._work_indicator_items = []

        # --- 主窗口 ---
        self.root = tk.Tk()
        self.root.overrideredirect(True)
        self.root.attributes('-topmost', True)
        self.transparent_color = 'gray15'
        self.root.attributes('-transparentcolor', self.transparent_color)

        # --- 画布 ---
        self.canvas = tk.Canvas(
            self.root,
            width=TARGET_SIZE,
            height=TARGET_SIZE,
            bg=self.transparent_color,
            highlightthickness=0
        )
        self.canvas.pack()

        self._switch_to_category("idle")
        self._position_window()

        # --- 事件绑定 ---
        self.canvas.bind("<ButtonPress-1>", self._on_press)
        self.canvas.bind("<B1-Motion>", self._on_drag)
        self.canvas.bind("<ButtonRelease-1>", self._on_release)
        self.canvas.bind("<Button-3>", self._show_menu)
        self.canvas.bind("<Double-Button-1>", self._on_double_click)

        # --- 右键菜单 ---
        self.menu = tk.Menu(self.root, tearoff=0)
        self._build_menu()

        # --- 开机自启动 ---
        self.root.after(800, self._check_auto_start)

        # --- 网络通信 ---
        self._water_idle_minutes = 0          # 设备传来的未喝水时长
        self.network = NetworkServer(PET_PORT, self._on_network_message)

        # --- 启动循环 ---
        self._animate_gif()
        self._poll_mouse()
        self._schedule_behavior()
        self._schedule_wander()
        self.network.start()
        self.root.mainloop()
        self.network.stop()

    # ==================== GIF 加载 ====================

    def _load_gif(self, gif_path):
        """加载 GIF，等比缩放后居中贴在 TARGET_SIZE 画布上"""
        img = Image.open(gif_path)
        self.frames = []
        self.delays = []
        for frame in ImageSequence.Iterator(img):
            rgba = frame.convert('RGBA')
            # 等比缩放，保持宽高比
            rgba.thumbnail((TARGET_SIZE, TARGET_SIZE), Image.LANCZOS)
            # 居中贴在 280x280 透明画布上
            canvas = Image.new('RGBA', (TARGET_SIZE, TARGET_SIZE), (0, 0, 0, 0))
            ox = (TARGET_SIZE - rgba.width) // 2
            oy = (TARGET_SIZE - rgba.height) // 2
            canvas.paste(rgba, (ox, oy))
            self.frames.append(ImageTk.PhotoImage(canvas))
            self.delays.append(frame.info.get('duration', 100))
        self.gif_width = TARGET_SIZE
        self.gif_height = TARGET_SIZE

    def _switch_to_gif(self, gif_data):
        self.current_gif = gif_data
        self._load_gif(gif_data["path"])
        # 确保画布和窗口尺寸一致
        self.canvas.config(width=self.gif_width, height=self.gif_height)
        if hasattr(self, 'pet_image'):
            self.canvas.itemconfig(self.pet_image, image=self.frames[0])
        else:
            self.pet_image = self.canvas.create_image(
                0, 0, anchor='nw', image=self.frames[0]
            )
        self.current_frame = 0
        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()
        self.root.geometry(f"{self.gif_width}x{self.gif_height}+{cur_x}+{cur_y}")

    # ==================== 分类选择 ====================

    def _pick_gif(self, category):
        candidates = [g for g in self.all_gifs if g["category"] == category]
        if self.current_gif and len(candidates) > 1:
            others = [g for g in candidates if g["path"] != self.current_gif["path"]]
            if others:
                candidates = others
        return random.choice(candidates) if candidates else None

    def _switch_to_category(self, category):
        gif_data = self._pick_gif(category)
        if gif_data:
            self._switch_to_gif(gif_data)
            self.current_state = category

    # ==================== 模式切换 ====================

    def _set_mode(self, mode):
        old_mode = self.current_mode
        self.current_mode = mode

        if self.auto_return_timer:
            self.root.after_cancel(self.auto_return_timer)
            self.auto_return_timer = None

        if mode == MODE_WORK:
            self._enter_work_mode()
        elif mode == MODE_COMPANION:
            self.root.attributes('-topmost', True)
            if old_mode == MODE_WORK:
                self._hide_work_indicator()
                self._wake_up_animation()
            else:
                self._schedule_behavior()
                self._schedule_wander()
        elif mode == MODE_FREE:
            self.root.attributes('-topmost', True)
            if old_mode == MODE_WORK:
                self._hide_work_indicator()
                self._wake_up_animation()
            else:
                self._schedule_behavior()
                self._schedule_wander()

        if old_mode == MODE_WORK and mode != MODE_WORK:
            self.is_performing = False
            self._cancel_work_collapse()

    # ==================== 工作模式 —— 缩进图标 + 鼠标感应展开 ====================

    def _enter_work_mode(self):
        """进入工作模式：缩成小图标靠边，鼠标靠近时展开"""
        self.is_performing = False
        self._cancel_work_collapse()
        if self.behavior_timer:
            self.root.after_cancel(self.behavior_timer)
            self.behavior_timer = None
        if self.wander_timer:
            self.root.after_cancel(self.wander_timer)
            self.wander_timer = None

        self._switch_to_category("idle")
        self._work_expanded = False
        # 先定位窗口，再画图标（顺序重要！）
        self._position_work_collapsed()
        self.root.update_idletasks()
        self._show_work_indicator()

    def _show_work_indicator(self):
        """在画布的可见角落绘制缩进小图标"""
        self._hide_work_indicator()
        self.root.update_idletasks()  # 确保几何信息是最新的
        self.canvas.itemconfig(self.pet_image, state='hidden')

        r = WORK_INDICATOR_SIZE // 2
        pad = r + 5  # 图标中心到画布边缘的距离

        # 根据停靠的屏幕边缘确定图标在画布上的位置
        wx = self.root.winfo_x()
        wy = self.root.winfo_y()
        edge = self._nearest_edge(wx, wy)

        if edge == 'left':
            # 窗口左边缘贴屏幕左边 → 画布右侧可见 → 图标靠右
            cx, cy = self.gif_width - pad, self.gif_height // 2
        elif edge == 'right':
            # 画布左侧可见 → 图标靠左
            cx, cy = pad, self.gif_height // 2
        elif edge == 'top':
            # 画布底部可见 → 图标靠下
            cx, cy = self.gif_width // 2, self.gif_height - pad
        else:  # bottom
            # 画布顶部可见 → 图标靠上
            cx, cy = self.gif_width // 2, pad

        items = []
        items.append(self.canvas.create_oval(
            cx - r, cy - r, cx + r, cy + r,
            fill='#FF8C42', outline='#E07B3A', width=2,
            tags='work_ind'
        ))
        items.append(self.canvas.create_text(
            cx, cy - 2, text="🐕",
            font=("Segoe UI Emoji", WORK_INDICATOR_SIZE - 20),
            tags='work_ind'
        ))
        self._work_indicator_items = items

    def _hide_work_indicator(self):
        """移除缩进图标，恢复宠物显示"""
        for item in self._work_indicator_items:
            self.canvas.delete(item)
        self._work_indicator_items = []
        if hasattr(self, 'pet_image'):
            self.canvas.itemconfig(self.pet_image, state='normal')

    def _position_work_collapsed(self):
        """将窗口放到屏幕左下角边缘（仅露出图标）"""
        screen_h = self.root.winfo_screenheight()
        x = -self.gif_width + WORK_INDICATOR_SIZE + 6
        y = screen_h - WORK_INDICATOR_SIZE - 20
        self.root.attributes('-topmost', True)
        self.root.geometry(f"{self.gif_width}x{self.gif_height}+{x}+{y}")

    def _expand_work_pet(self):
        """鼠标靠近 → 宠物从边缘滑出"""
        if self._work_expanded or self.is_performing:
            return
        self._work_expanded = True
        self._cancel_work_collapse()
        self._hide_work_indicator()

        # 计算展开目标位置
        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()
        sw = self.root.winfo_screenwidth()
        sh = self.root.winfo_screenheight()

        # 沿当前边缘滑出到完全可见位置
        nearest = self._nearest_edge(cur_x, cur_y)
        if nearest == 'left':
            tx, ty = 20, cur_y
        elif nearest == 'right':
            tx, ty = sw - self.gif_width - 20, cur_y
        elif nearest == 'top':
            tx, ty = cur_x, 20
        else:  # bottom
            tx, ty = cur_x, sh - self.gif_height - 20

        self.is_performing = True
        self._animate_move_to(cur_x, cur_y, tx, ty,
                              steps=12, interval=20,
                              on_arrive=self._on_work_expanded)

    def _on_work_expanded(self):
        """展开完成"""
        self.is_performing = False
        self.canvas.itemconfig(self.pet_image, state='normal')

    def _collapse_work_pet(self):
        """鼠标离开 → 宠物缩回边缘"""
        if not self._work_expanded or self.dragging:
            return
        self._work_expanded = False
        self._cancel_work_collapse()

        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()
        screen_h = self.root.winfo_screenheight()

        nearest = self._nearest_edge(cur_x, cur_y)
        if nearest == 'left':
            tx = -self.gif_width + WORK_INDICATOR_SIZE + 6
            ty = cur_y
        elif nearest == 'right':
            tx = self.root.winfo_screenwidth() - WORK_INDICATOR_SIZE - 6
            ty = cur_y
        elif nearest == 'top':
            tx = cur_x
            ty = -self.gif_height + WORK_INDICATOR_SIZE + 6
        else:  # bottom
            tx = cur_x
            ty = screen_h - WORK_INDICATOR_SIZE - 20

        self.is_performing = True
        self._animate_move_to(cur_x, cur_y, tx, ty,
                              steps=12, interval=20,
                              on_arrive=self._on_work_collapsed)

    def _on_work_collapsed(self):
        """缩回完成"""
        self.is_performing = False
        self._show_work_indicator()

    def _nearest_edge(self, x, y):
        """判断坐标靠近哪条屏幕边缘"""
        sw = self.root.winfo_screenwidth()
        sh = self.root.winfo_screenheight()
        dist_left = x + self.gif_width
        dist_right = sw - x
        dist_top = y + self.gif_height
        dist_bottom = sh - y
        closest = min(dist_left, dist_right, dist_top, dist_bottom)
        if closest == dist_left:
            return 'left'
        elif closest == dist_right:
            return 'right'
        elif closest == dist_top:
            return 'top'
        else:
            return 'bottom'

    def _schedule_work_collapse(self):
        """鼠标离开后延迟收回"""
        self._cancel_work_collapse()
        self._work_collapse_timer = self.root.after(
            WORK_COLLAPSE_DELAY_MS, self._collapse_work_pet
        )

    def _cancel_work_collapse(self):
        if self._work_collapse_timer:
            self.root.after_cancel(self._work_collapse_timer)
            self._work_collapse_timer = None

    # ==================== 唤醒动画 ====================

    def _wake_up_animation(self):
        screen_h = self.root.winfo_screenheight()
        target_x = 50
        target_y = screen_h - self.gif_height - 50

        happy = self.gif_by_name.get("开心到跳起")
        if not happy:
            happy = self.gif_by_name.get("开心到跳起2")
        if happy:
            self._switch_to_gif(happy)

        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()
        self.is_performing = True
        self._animate_move_to(cur_x, cur_y, target_x, target_y,
                              steps=15, interval=20,
                              on_arrive=self._on_wake_up_done)

    def _on_wake_up_done(self):
        self.is_performing = False
        self._switch_to_category("idle")
        self._schedule_behavior()
        self._schedule_wander()

    def _on_double_click(self, event):
        if self.current_mode == MODE_WORK:
            self._set_mode(MODE_COMPANION)

    # ==================== 边缘检测 ====================

    def _is_in_edge_zone(self):
        x = self.root.winfo_x()
        y = self.root.winfo_y()
        sw = self.root.winfo_screenwidth()
        sh = self.root.winfo_screenheight()
        return ((sh - self.gif_height - y) <= EDGE_MARGIN
                or (sw - self.gif_width - x) <= EDGE_MARGIN
                or x <= EDGE_MARGIN
                or y <= EDGE_MARGIN)

    def _nearest_edge_position(self):
        x = self.root.winfo_x()
        y = self.root.winfo_y()
        sw = self.root.winfo_screenwidth()
        sh = self.root.winfo_screenheight()
        dists = {
            'bottom': sh - self.gif_height - y,
            'right': sw - self.gif_width - x,
            'left': x,
            'top': y,
        }
        closest = min(dists, key=dists.get)
        if closest == 'bottom':
            return x, sh - self.gif_height - random.randint(5, EDGE_MARGIN)
        elif closest == 'right':
            return sw - self.gif_width - random.randint(5, EDGE_MARGIN), y
        elif closest == 'left':
            return random.randint(5, EDGE_MARGIN), y
        else:
            return x, random.randint(5, EDGE_MARGIN)

    def _do_auto_return(self):
        if self.is_performing or self.dragging:
            return
        if self._is_in_edge_zone():
            return
        self._last_drag_time = 0

        target_x, target_y = self._nearest_edge_position()
        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()

        run_gif = self.gif_by_name.get("奔跑")
        if run_gif:
            self._switch_to_gif(run_gif)

        self._animate_move_to(cur_x, cur_y, target_x, target_y,
                              steps=max(15, int(abs(target_x - cur_x) / 15)),
                              interval=25,
                              on_arrive=lambda: self._switch_to_category("idle"))

    # ==================== 漫步逻辑 ====================

    def _random_edge_position(self):
        """在屏幕四周边缘区域内随机选一个位置"""
        screen_w = self.root.winfo_screenwidth()
        screen_h = self.root.winfo_screenheight()
        if self.current_mode == MODE_FREE:
            return (random.randint(20, max(20, screen_w - self.gif_width - 20)),
                    random.randint(20, max(20, screen_h - self.gif_height - 20)))

        # 陪伴模式：80% 沿当前边缘移动，20% 换到相邻边缘
        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()
        cur_edge = self._nearest_edge(cur_x, cur_y)
        if random.random() < 0.8:
            edge = cur_edge
        else:
            others = [e for e in ['bottom', 'right', 'left', 'top'] if e != cur_edge]
            edge = random.choice(others)

        if edge == 'bottom':
            return (random.randint(50, max(50, screen_w - self.gif_width - 50)),
                    screen_h - self.gif_height - random.randint(5, EDGE_MARGIN))
        elif edge == 'right':
            return (screen_w - self.gif_width - random.randint(5, EDGE_MARGIN),
                    random.randint(50, max(50, screen_h - self.gif_height - 50)))
        elif edge == 'left':
            return (random.randint(5, EDGE_MARGIN),
                    random.randint(50, max(50, screen_h - self.gif_height - 50)))
        else:
            return (random.randint(50, max(50, screen_w - self.gif_width - 50)),
                    random.randint(5, EDGE_MARGIN))

    def _schedule_wander(self):
        if self.current_mode == MODE_WORK:
            return
        if self.wander_timer:
            self.root.after_cancel(self.wander_timer)
        interval = random.randint(10000, 30000) if self.current_mode == MODE_FREE else random.randint(15000, 45000)
        self.wander_timer = self.root.after(interval, self._do_wander)

    def _do_wander(self):
        if self.is_performing or self.dragging or self.current_mode == MODE_WORK:
            self._schedule_wander()
            return
        new_x, new_y = self._random_edge_position()
        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()
        dist = math.sqrt((new_x - cur_x) ** 2 + (new_y - cur_y) ** 2)
        if dist > 80:
            run_gif = self.gif_by_name.get("奔跑")
            if run_gif:
                self._switch_to_gif(run_gif)
            self._animate_move_to(cur_x, cur_y, new_x, new_y,
                                  steps=max(15, int(dist / 12)),
                                  interval=25,
                                  on_arrive=lambda: self._switch_to_category("idle"))
        else:
            self.root.geometry(f"{self.gif_width}x{self.gif_height}+{new_x}+{new_y}")
        self._schedule_wander()

    # ==================== 智能行为调度 ====================

    def _schedule_behavior(self):
        if self.is_performing or self.current_mode == MODE_WORK:
            return
        dist = self.mouse_distance
        if dist < TOUCH_DIST:
            interval = random.randint(2000, 5000)
        elif dist < NEAR_DIST:
            interval = random.randint(6000, 15000)
        else:
            interval = random.randint(15000, 40000)
        if self.behavior_timer:
            self.root.after_cancel(self.behavior_timer)
        self.behavior_timer = self.root.after(interval, self._update_behavior)

    def _update_behavior(self):
        if self.is_performing or self.current_mode == MODE_WORK:
            self._schedule_behavior()
            return
        now_ts = datetime.now().timestamp() * 1000
        hour = datetime.now().hour
        dist = self.mouse_distance

        if dist < TOUCH_DIST and (now_ts - self.last_reaction_time) > REACTION_COOLDOWN_MS:
            self._switch_to_category("surprised")
            self.last_reaction_time = now_ts
            self._schedule_one_shot_return()
            self._schedule_behavior()
            return
        if dist < NEAR_DIST and random.random() < 0.4:
            self._switch_to_category("excited")
            self._schedule_behavior()
            return
        time_cat = self._time_preferred_category(hour)
        if time_cat and random.random() < 0.45:
            self._switch_to_category(time_cat)
        else:
            self._switch_to_category("idle")
        self._schedule_behavior()

    def _time_preferred_category(self, hour):
        if 6 <= hour < 9:
            return random.choice(["working", "working", "idle"])
        elif 9 <= hour < 17:
            return None
        elif 17 <= hour < 22:
            return random.choice(["excited", "idle", "idle"])
        else:
            return random.choice(["idle", "idle", "attention"])

    def _schedule_one_shot_return(self):
        duration = sum(self.delays)
        self.root.after(duration, lambda: self._return_to_idle_if_surprised())

    def _return_to_idle_if_surprised(self):
        if self.current_state == "surprised" and not self.is_performing:
            self._switch_to_category("idle")
            self._schedule_behavior()

    # ==================== 移动动画 ====================

    def _animate_move_to(self, from_x, from_y, to_x, to_y, steps, interval, on_arrive):
        self._move_step = 0
        self._move_total_steps = steps
        self._move_from_x = from_x
        self._move_from_y = from_y
        self._move_to_x = to_x
        self._move_to_y = to_y
        self._move_interval = interval
        self._move_on_arrive = on_arrive
        self._do_move_step()

    def _do_move_step(self):
        self._move_step += 1
        if self._move_step > self._move_total_steps:
            self.root.geometry(
                f"{self.gif_width}x{self.gif_height}+"
                f"{self._move_to_x}+{self._move_to_y}"
            )
            cb = self._move_on_arrive
            self._move_on_arrive = None
            if cb:
                cb()
            return
        t = self._move_step / self._move_total_steps
        eased = 1 - (1 - t) ** 2
        cur_x = int(self._move_from_x + (self._move_to_x - self._move_from_x) * eased)
        cur_y = int(self._move_from_y + (self._move_to_y - self._move_from_y) * eased)
        self.root.geometry(f"{self.gif_width}x{self.gif_height}+{cur_x}+{cur_y}")
        self.root.after(self._move_interval, self._do_move_step)

    # ==================== 鼠标追踪 ====================

    def _poll_mouse(self):
        try:
            mx, my = self.root.winfo_pointerxy()
            px = self.root.winfo_x() + self.gif_width // 2
            py = self.root.winfo_y() + self.gif_height // 2
            self.mouse_distance = math.sqrt((mx - px) ** 2 + (my - py) ** 2)

            now_ts = datetime.now().timestamp() * 1000
            now_sec = datetime.now().timestamp()

            # --- 工作模式：鼠标靠近 → 展开，离开 → 收回 ---
            if self.current_mode == MODE_WORK and not self.dragging and not self.is_performing:
                if self.mouse_distance < WORK_EXPAND_DIST:
                    if not self._work_expanded:
                        self._expand_work_pet()
                    self._cancel_work_collapse()
                elif self._work_expanded:
                    if not self._work_collapse_timer:
                        self._schedule_work_collapse()

            # --- 鼠标碰到 → 惊讶（非工作模式） ---
            if (not self.is_performing
                    and self.current_mode != MODE_WORK
                    and self.mouse_distance < TOUCH_DIST
                    and (now_ts - self.last_reaction_time) > REACTION_COOLDOWN_MS
                    and self.current_state != "surprised"):
                self._switch_to_category("surprised")
                self.last_reaction_time = now_ts
                self._schedule_one_shot_return()
                self._schedule_behavior()

            # --- 陪伴模式：非边缘区停留超时 → 自动返回 ---
            if (self.current_mode == MODE_COMPANION
                    and not self.is_performing
                    and not self.dragging
                    and not self._is_in_edge_zone()):
                if self._out_of_edge_since == 0:
                    self._out_of_edge_since = now_sec
                elif (now_sec - self._out_of_edge_since) > (AUTO_RETURN_DELAY_MS / 1000):
                    self._do_auto_return()
                    self._out_of_edge_since = 0
            else:
                self._out_of_edge_since = 0
        except Exception:
            pass
        self.root.after(MOUSE_POLL_MS, self._poll_mouse)

    # ==================== 窗口定位 ====================

    def _position_window(self):
        screen_w = self.root.winfo_screenwidth()
        screen_h = self.root.winfo_screenheight()
        x = screen_w - self.gif_width - 50
        y = screen_h - self.gif_height - 100
        self.root.geometry(f'{self.gif_width}x{self.gif_height}+{x}+{y}')

    # ==================== 右键菜单 ====================

    def _build_menu(self):
        self.menu.delete(0, "end")
        for g in self.all_gifs:
            self.menu.add_command(
                label=g["name"],
                command=lambda p=g: self._switch_to_gif(p)
            )
        self.menu.add_separator()

        mode_menu = tk.Menu(self.menu, tearoff=0)
        for mode_key in [MODE_FREE, MODE_COMPANION, MODE_WORK]:
            label = MODE_LABELS[mode_key]
            if self.current_mode == mode_key:
                label = "✔ " + label
            mode_menu.add_command(
                label=label,
                command=lambda m=mode_key: self._set_mode(m)
            )
        self.menu.add_cascade(label="🔄 切换模式", menu=mode_menu)
        self.menu.add_separator()
        self.menu.add_command(label="💧 提醒喝水", command=self._remind_water)
        self.menu.add_command(label="🪑 久坐提醒", command=self._remind_sedentary)
        self.menu.add_command(label="🧘 坐姿提醒", command=self._remind_posture)
        self.menu.add_separator()
        status = "✅ 开" if self._is_auto_start_enabled() else "❌ 关"
        self.menu.add_command(
            label="🔁 开机自启动：" + status,
            command=self._toggle_auto_start
        )
        self.menu.add_separator()
        self.menu.add_command(label="❌ 退出", command=self.root.destroy)

    def _refresh_menu(self):
        self._build_menu()

    # ==================== 开机自启动 ====================

    def _get_exe_path(self):
        if getattr(sys, 'frozen', False):
            return sys.executable
        return sys.argv[0]

    def _is_auto_start_enabled(self):
        try:
            key = winreg.OpenKey(winreg.HKEY_CURRENT_USER,
                                 r"Software\Microsoft\Windows\CurrentVersion\Run",
                                 0, winreg.KEY_READ)
            _ = winreg.QueryValueEx(key, AUTO_START_KEY)
            winreg.CloseKey(key)
            return True
        except (FileNotFoundError, Exception):
            return False

    def _set_auto_start(self, enable):
        try:
            key = winreg.OpenKey(winreg.HKEY_CURRENT_USER,
                                 r"Software\Microsoft\Windows\CurrentVersion\Run",
                                 0, winreg.KEY_SET_VALUE)
            if enable:
                winreg.SetValueEx(key, AUTO_START_KEY, 0,
                                  winreg.REG_SZ, self._get_exe_path())
            else:
                try:
                    winreg.DeleteValue(key, AUTO_START_KEY)
                except FileNotFoundError:
                    pass
            winreg.CloseKey(key)
            return True
        except Exception as e:
            print(f"开机自启动设置失败: {e}")
            return False

    def _check_auto_start(self):
        if self._is_auto_start_enabled():
            return
        if self._ask_auto_start():
            self._set_auto_start(True)

    def _ask_auto_start(self):
        dialog = tk.Toplevel(self.root)
        dialog.title("开机自启动")
        dialog.geometry("300x130")
        dialog.resizable(False, False)
        dialog.attributes('-topmost', True)
        dialog.update_idletasks()
        sw = dialog.winfo_screenwidth()
        sh = dialog.winfo_screenheight()
        w = dialog.winfo_width()
        h = dialog.winfo_height()
        dialog.geometry(f'+{(sw - w) // 2}+{(sh - h) // 2}')

        tk.Label(
            dialog, text="🐕  是否让桌面宠物开机自启动？",
            font=("Microsoft YaHei", 10), pady=15
        ).pack()

        btn_frame = tk.Frame(dialog)
        btn_frame.pack(pady=5)
        result = {"value": False}

        tk.Button(btn_frame, text="是", width=8,
                  command=lambda: [result.update(value=True), dialog.destroy()]
                  ).pack(side=tk.LEFT, padx=10)
        tk.Button(btn_frame, text="否", width=8,
                  command=dialog.destroy
                  ).pack(side=tk.LEFT, padx=10)

        dialog.grab_set()
        dialog.focus_force()
        self.root.wait_window(dialog)
        return result["value"]

    def _toggle_auto_start(self):
        enabled = self._is_auto_start_enabled()
        if self._set_auto_start(not enabled):
            self._refresh_menu()

    # ==================== 网络通信 ====================

    def _on_network_message(self, msg):
        """收到设备消息（来自网络线程，切回 UI 线程处理）"""
        self.root.after(0, lambda: self._handle_device_message(msg))

    def _handle_device_message(self, msg):
        """处理设备发来的指令"""
        msg_type = msg.get("type", "")

        if msg_type == "water_reminder":
            # 设备触发喝水提醒，附带未喝水时长（分钟）
            self._water_idle_minutes = msg.get("data", {}).get("idle_minutes", 0)
            self._remind_water()

        elif msg_type == "water_dismissed_by_device":
            # 用户在设备端点击了忽略 → 关闭 PC 弹窗
            self._destroy_popup()
            self._return_to_saved_or_edge()

        elif msg_type == "water_snoozed_by_device":
            # 用户在设备端点击了推迟 → 关闭 PC 弹窗 + 5 分钟后再次提醒
            self._destroy_popup()
            self._return_to_saved_or_edge(
                then_callback=lambda: self.root.after(300000, self._remind_water)
            )

        elif msg_type == "water_drunk":
            # 设备检测到用户已喝水 → 关闭 PC 弹窗
            self._destroy_popup()
            self._return_to_saved_or_edge()

    def _send_to_device(self, msg_dict):
        """向设备发送消息（线程安全）"""
        self.network.send(msg_dict)

    # ==================== 通用提醒框架 ====================

    def _start_reminder(self, emoji_header, title, body, remind_method,
                        notify_device=False):
        """通用提醒：奔跑到中央 → 扒屏幕 → 显示弹窗"""
        if self.is_performing:
            return
        if self.current_mode == MODE_WORK:
            self._set_mode(MODE_COMPANION)
            self.root.after(600, lambda: self._start_reminder(
                emoji_header, title, body, remind_method, notify_device))
            return

        self.is_performing = True
        self.saved_x = self.root.winfo_x()
        self.saved_y = self.root.winfo_y()

        if self.behavior_timer:
            self.root.after_cancel(self.behavior_timer)
            self.behavior_timer = None
        if self.wander_timer:
            self.root.after_cancel(self.wander_timer)
            self.wander_timer = None

        run_gif = self.gif_by_name.get("奔跑")
        if run_gif:
            self._switch_to_gif(run_gif)

        screen_w = self.root.winfo_screenwidth()
        screen_h = self.root.winfo_screenheight()
        target_x = (screen_w - self.gif_width) // 2
        target_y = (screen_h - self.gif_height) // 2 - 80

        self._animate_move_to(
            self.saved_x, self.saved_y,
            target_x, target_y,
            steps=30, interval=25,
            on_arrive=lambda: self._on_reminder_arrive(
                emoji_header, title, body, remind_method, notify_device)
        )

    def _on_reminder_arrive(self, emoji_header, title, body, remind_method,
                            notify_device=False):
        """到达中央：播放扒屏幕，然后显示提醒弹窗"""
        scratch_gif = self.gif_by_name.get("扒屏幕")
        if scratch_gif:
            self._switch_to_gif(scratch_gif)
        self.root.after(300, lambda: self._show_reminder_popup(
            emoji_header, title, body, remind_method, notify_device))

    def _return_to_saved_or_edge(self, then_callback=None):
        run_gif = self.gif_by_name.get("奔跑")
        if run_gif:
            self._switch_to_gif(run_gif)

        cur_x = self.root.winfo_x()
        cur_y = self.root.winfo_y()

        if self.current_mode == MODE_COMPANION and not self._is_in_edge_zone():
            target_x, target_y = self._nearest_edge_position()
        else:
            target_x, target_y = self.saved_x, self.saved_y

        self._animate_move_to(
            cur_x, cur_y, target_x, target_y,
            steps=25, interval=25,
            on_arrive=lambda: self._on_return_complete(then_callback)
        )

    def _on_return_complete(self, then_callback=None):
        self.is_performing = False
        self._switch_to_category("idle")
        self._schedule_behavior()
        self._schedule_wander()
        if then_callback:
            then_callback()

    # ==================== 提醒弹窗 ====================

    def _show_reminder_popup(self, emoji_header, title, body, remind_method,
                             notify_device=False):
        """显示通用提醒弹窗"""
        self._destroy_popup()

        popup = tk.Toplevel(self.root)
        popup.title("")
        popup.overrideredirect(True)
        popup.attributes('-topmost', True)
        popup.configure(bg='#FFF8E7')
        self.water_popup = popup

        tk.Label(popup, text=emoji_header,
                 font=("Segoe UI Emoji", 20), bg='#FFF8E7').pack(pady=(12, 0))
        tk.Label(popup, text=title,
                 font=("Microsoft YaHei", 14, "bold"),
                 fg='#E06B3C', bg='#FFF8E7').pack(pady=(4, 6))
        tk.Label(popup, text=body,
                 font=("Microsoft YaHei", 10),
                 fg='#555555', bg='#FFF8E7', justify=tk.CENTER).pack(pady=(0, 6))

        countdown_label = tk.Label(
            popup,
            text=f"（{POPUP_AUTO_DISMISS_MS // 1000} 秒后自动提醒）",
            font=("Microsoft YaHei", 8), fg='#AAAAAA', bg='#FFF8E7'
        )
        countdown_label.pack(pady=(0, 4))

        btn_frame = tk.Frame(popup, bg='#FFF8E7')
        btn_frame.pack(pady=(0, 12))

        def on_dismiss():
            self._destroy_popup()
            if notify_device:
                self._send_to_device({"type": "water_dismissed"})
            self._return_to_saved_or_edge()

        def on_snooze():
            self._destroy_popup()
            if notify_device:
                self._send_to_device({"type": "water_snoozed"})
            self._return_to_saved_or_edge(
                then_callback=lambda: self.root.after(300000, remind_method)
            )

        tk.Button(btn_frame, text="✅ 知道啦", width=12, height=1,
                  font=("Microsoft YaHei", 10),
                  bg='#7EC8A3', fg='white', bd=0, cursor='hand2',
                  activebackground='#5FA882',
                  command=on_dismiss).pack(side=tk.LEFT, padx=5)
        tk.Button(btn_frame, text="🔔 5分钟后再提醒", width=16, height=1,
                  font=("Microsoft YaHei", 10),
                  bg='#F0B27A', fg='white', bd=0, cursor='hand2',
                  activebackground='#D4955A',
                  command=on_snooze).pack(side=tk.LEFT, padx=5)

        popup.update_idletasks()
        pw = popup.winfo_reqwidth()
        ph = popup.winfo_reqheight()
        pet_x = self.root.winfo_x()
        pet_y = self.root.winfo_y()

        popup_x = pet_x + (self.gif_width - pw) // 2
        popup_y = pet_y - ph - 20
        if popup_y < 10:
            popup_y = pet_y + self.gif_height + 10
        popup_x = max(10, min(popup_x, self.root.winfo_screenwidth() - pw - 10))
        popup.geometry(f'+{popup_x}+{popup_y}')

        self._start_popup_countdown(
            POPUP_AUTO_DISMISS_MS // 1000, countdown_label, on_snooze
        )

    def _start_popup_countdown(self, remaining, label, on_timeout):
        if not self.water_popup:
            return
        if remaining <= 0:
            if self.water_popup:
                on_timeout()
            return
        label.config(text=f"（{remaining} 秒后自动提醒）")
        self.popup_dismiss_timer = self.root.after(
            1000, lambda: self._start_popup_countdown(remaining - 1, label, on_timeout)
        )

    def _destroy_popup(self):
        if self.popup_dismiss_timer:
            self.root.after_cancel(self.popup_dismiss_timer)
            self.popup_dismiss_timer = None
        if self.water_popup:
            try:
                self.water_popup.destroy()
            except Exception:
                pass
            self.water_popup = None

    # ==================== 三项提醒 ====================

    def _remind_water(self):
        """💧 喝水提醒（支持设备通信）"""
        if self._water_idle_minutes > 0:
            body = (f"你已经 {self._water_idle_minutes} 分钟没喝水了\n"
                    f"记得补充水分，好好休息一下哦 ❤️")
        else:
            body = "你已经努力工作了这么久\n记得补充水分，好好休息一下哦 ❤️"
        self._start_reminder(
            "🐕💧🐕",
            "主人！该喝水啦～",
            body,
            self._remind_water,
            notify_device=True
        )

    def _remind_sedentary(self):
        """🪑 久坐提醒"""
        self._start_reminder(
            "🪑⚠️🪑",
            "主人！坐太久啦～",
            "已经坐了很长时间了\n起来走动一下，伸个懒腰吧 💪",
            self._remind_sedentary
        )

    def _remind_posture(self):
        """🧘 坐姿提醒"""
        self._start_reminder(
            "🧘⚠️🧘",
            "主人！注意坐姿哦～",
            "弯腰驼背对脊椎可不好\n挺直腰背，调整一下坐姿吧 🌟",
            self._remind_posture
        )

    # ==================== 动画播放 ====================

    def _animate_gif(self):
        if not self.frames:
            return
        self.current_frame = (self.current_frame + 1) % len(self.frames)
        self.canvas.itemconfig(self.pet_image, image=self.frames[self.current_frame])
        self.root.after(self.delays[self.current_frame], self._animate_gif)

    # ==================== 鼠标交互 ====================

    def _on_press(self, event):
        # 工作模式：单击展开
        if self.current_mode == MODE_WORK and not self._work_expanded:
            self._expand_work_pet()
            return

        self._drag_offset_x = event.x_root - self.root.winfo_x()
        self._drag_offset_y = event.y_root - self.root.winfo_y()
        self.dragging = True

    def _on_drag(self, event):
        if not self.dragging:
            return
        new_x = event.x_root - self._drag_offset_x
        new_y = event.y_root - self._drag_offset_y

        # 工作模式：拖动约束在屏幕边缘，不能拖到中间
        if self.current_mode == MODE_WORK:
            sw = self.root.winfo_screenwidth()
            sh = self.root.winfo_screenheight()
            n_edge = self._nearest_edge(new_x, new_y)
            if n_edge == 'left':
                new_x = max(-self.gif_width + 8, min(new_x, WORK_DRAG_MAX_EDGE_DIST))
            elif n_edge == 'right':
                new_x = min(sw - 8, max(new_x, sw - self.gif_width - WORK_DRAG_MAX_EDGE_DIST))
            elif n_edge == 'top':
                new_y = max(-self.gif_height + 8, min(new_y, WORK_DRAG_MAX_EDGE_DIST))
            else:  # bottom
                new_y = min(sh - 8, max(new_y, sh - self.gif_height - WORK_DRAG_MAX_EDGE_DIST))

        self.root.geometry(f"+{new_x}+{new_y}")
        self._last_drag_time = datetime.now().timestamp()

        # 工作模式拖动时更新指示器位置
        if self.current_mode == MODE_WORK and not self._work_expanded:
            self.root.update_idletasks()
            self._show_work_indicator()

    def _on_release(self, event):
        self.dragging = False

        # 工作模式：松手后吸附回最近的边缘
        if self.current_mode == MODE_WORK:
            cur_x = self.root.winfo_x()
            cur_y = self.root.winfo_y()
            sw = self.root.winfo_screenwidth()
            sh = self.root.winfo_screenheight()
            n_edge = self._nearest_edge(cur_x, cur_y)
            if n_edge == 'left':
                snap_x = -self.gif_width + WORK_INDICATOR_SIZE + 6
                snap_y = cur_y
            elif n_edge == 'right':
                snap_x = sw - WORK_INDICATOR_SIZE - 6
                snap_y = cur_y
            elif n_edge == 'top':
                snap_x = cur_x
                snap_y = -self.gif_height + WORK_INDICATOR_SIZE + 6
            else:
                snap_x = cur_x
                snap_y = sh - WORK_INDICATOR_SIZE - 20
            self.root.geometry(f"{self.gif_width}x{self.gif_height}+{snap_x}+{snap_y}")
            self.root.update_idletasks()
            self._work_expanded = False
            self._show_work_indicator()

    def _show_menu(self, event):
        self._refresh_menu()
        self.menu.post(event.x_root, event.y_root)


if __name__ == "__main__":
    DogPet()

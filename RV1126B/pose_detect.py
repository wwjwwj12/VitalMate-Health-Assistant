"""
面部椭球建模 + 3D 可视化
  双目 → 校正 → 下采样 → SGBM 深度图
  → YOLO-pose 关键点 → 面部 ROI（椭圆 + 肤色滤波）
  → PCA 椭球拟合 → Open3D 显示
"""

import numpy as np
import cv2
from ultralytics import YOLO
import open3d as o3d

# ============================================================================
# 0. 配置
# ============================================================================

DS_SCALE  = 1.0 / 3.0
DS_WIDTH  = int(1920 * DS_SCALE)   # 640
DS_HEIGHT = int(1080 * DS_SCALE)   # 360

DEPTH_MIN = 300
DEPTH_MAX = 2500
POSE_CONF = 0.5

NUM_DISPARITIES = 128

# ============================================================================
# 1. 加载标定 & 缩放内参
# ============================================================================

print("加载标定参数...")
calib = np.load("stereo_rectify_params.npz")

map1_l = calib["map1_l"]
map2_l = calib["map2_l"]
map1_r = calib["map1_r"]
map2_r = calib["map2_r"]

K1 = calib["K1"]
T  = calib["T"]

fx_raw = K1[0, 0]
fy_raw = K1[1, 1]
cx_raw = K1[0, 2]
cy_raw = K1[1, 2]
baseline = np.linalg.norm(T)

fx = fx_raw * DS_SCALE
fy = fy_raw * DS_SCALE
cx = cx_raw * DS_SCALE
cy = cy_raw * DS_SCALE

print(f"内参 fx={fx_raw:.1f} fy={fy_raw:.1f} 基线={baseline:.1f}mm")
print(f"下采样 {DS_WIDTH}×{DS_HEIGHT}")

# ============================================================================
# 2. SGBM
# ============================================================================

stereo = cv2.StereoSGBM_create(
    minDisparity=0,
    numDisparities=NUM_DISPARITIES,
    blockSize=9,
    P1=8 * 3 * 9 * 9,
    P2=32 * 3 * 9 * 9,
    disp12MaxDiff=2,
    uniquenessRatio=5,
    speckleWindowSize=200,
    speckleRange=64,
    mode=cv2.StereoSGBM_MODE_SGBM_3WAY,
)

# ============================================================================
# 3. YOLO & 肤色检测
# ============================================================================

print("加载 YOLOv8-pose...")
model = YOLO("yolov8s-pose.pt")

# COCO 面部关键点: 0=nose, 1=left_eye, 2=right_eye, 3=left_ear, 4=right_ear
IDX_NOSE     = 0
IDX_LEFT_EYE  = 1
IDX_RIGHT_EYE = 2
IDX_LEFT_EAR  = 3
IDX_RIGHT_EAR = 4

# 肩膀/髋: 5=left_shoulder, 6=right_shoulder, 11=left_hip, 12=right_hip
IDX_LS = 5
IDX_RS = 6
IDX_LH = 11
IDX_RH = 12


def skin_mask_ycrcb(bgr):
    """
    YCrCb 肤色检测。
    Cr ∈ [135, 180], Cb ∈ [80, 130] 覆盖大部分亚洲/白种人肤色。
    返回 (h,w) bool 数组。
    """
    ycrcb = cv2.cvtColor(bgr, cv2.COLOR_BGR2YCrCb)
    Cr = ycrcb[:, :, 1]
    Cb = ycrcb[:, :, 2]
    mask = (Cr > 135) & (Cr < 180) & (Cb > 80) & (Cb < 130)
    return mask


def get_face_roi(keypoints, h, w):
    """
    从关键点生成面部椭圆 ROI。
    返回: (center_x, center_y, face_w, face_h)
    """
    needed = [IDX_NOSE, IDX_LEFT_EYE, IDX_RIGHT_EYE]
    if not all(keypoints[i, 2] > POSE_CONF for i in needed):
        return None

    nose = keypoints[IDX_NOSE, :2]
    le = keypoints[IDX_LEFT_EYE, :2]
    re = keypoints[IDX_RIGHT_EYE, :2]

    cx = (nose[0] + le[0] + re[0]) / 3.0
    cy = (nose[1] + le[1] + re[1]) / 3.0

    if keypoints[IDX_LEFT_EAR, 2] > POSE_CONF and keypoints[IDX_RIGHT_EAR, 2] > POSE_CONF:
        fw = np.linalg.norm(keypoints[IDX_LEFT_EAR, :2] - keypoints[IDX_RIGHT_EAR, :2]) * 0.75 / 2.0
    else:
        fw = np.linalg.norm(le - re) * 1.0
    fh = fw * 1.2

    return cx, cy, fw, fh


# ============================================================================
# 4. 面部分析函数
# ============================================================================

def extract_face_3d(depth, roi, skin_mask, min_points=20):
    """
    从深度图提取面部 3D 点（只取椭圆 ROI 内 + 肤色 + 深度有效的像素）。
    返回 (N,3) 点云或 None。
    """
    cx, cy, fw, fh = roi
    h, w = depth.shape

    # 椭圆 mask
    yy, xx = np.ogrid[:h, :w]
    ellipse = ((xx - cx) ** 2) / (fw ** 2) + ((yy - cy) ** 2) / (fh ** 2) <= 1.0

    # 有效深度
    valid_depth = (depth > DEPTH_MIN) & (depth < DEPTH_MAX)

    # 交集：椭圆 + 肤色 + 有效深度
    final_mask = ellipse & skin_mask & valid_depth
    ys, xs = np.where(final_mask)

    if len(ys) < min_points:
        return None

    Z = depth[ys, xs]
    # 二次离群过滤：深度距中位数超过 80mm 的剔除
    z_med = np.median(Z)
    keep = np.abs(Z - z_med) < 80
    if np.sum(keep) < min_points:
        return None

    ys, xs, Z = ys[keep], xs[keep], Z[keep]
    X = (xs - cx) * Z / fx
    Y = (ys - cy) * Z / fy

    return np.stack([X, Y, Z], axis=1)


def robust_kp_depth(px, py, depth_map, win=11):
    """
    在关键点 (px, py) 周围取 win×win 窗口，提取鲁棒深度值。
    先剔除无效深度，再剔除偏离中位数 >50mm 的离群点，取中位数。
    返回深度 (mm) 或 None。
    """
    h, w = depth_map.shape
    half = win // 2
    y1, y2 = max(0, int(py) - half), min(h, int(py) + half + 1)
    x1, x2 = max(0, int(px) - half), min(w, int(px) + half + 1)
    region = depth_map[y1:y2, x1:x2]
    valid = region[(region > DEPTH_MIN) & (region < DEPTH_MAX)]
    if len(valid) < 5:
        return None
    med = np.median(valid)
    valid = valid[np.abs(valid - med) < 50]
    if len(valid) < 3:
        return None
    return float(np.median(valid))


def fit_ellipsoid_pca(points):
    """PCA 椭球拟合，返回 (center, axes_matrix, radii, normal)。"""
    center = points.mean(axis=0)
    cov = np.cov((points - center).T)
    eigvals, eigvecs = np.linalg.eigh(cov)  # 升序

    radii = 2.0 * np.sqrt(eigvals)           # 升序
    radii = radii[::-1]                       # 降序
    axes = eigvecs[:, ::-1]                   # [大|中|小]

    normal = axes[:, 2].copy()
    if np.dot(normal, center) > 0:
        normal = -normal
        axes[:, 2] = -axes[:, 2]

    return center, axes, radii, normal


def rotation_z_to_dir(direction):
    """Rodrigues: Z轴 → direction 的旋转矩阵。"""
    z = np.array([0.0, 0.0, 1.0])
    v = np.cross(z, direction)
    s = np.linalg.norm(v)
    c = np.dot(z, direction)
    if s > 1e-10:
        vx = np.array([[0, -v[2], v[1]],
                       [v[2], 0, -v[0]],
                       [-v[1], v[0], 0]])
        return np.eye(3) + vx + vx @ vx * ((1 - c) / (s ** 2))
    return np.eye(3) if c > 0 else -np.eye(3)


def apply_transform(mesh, base_verts, T):
    """4×4 变换矩阵应用到 mesh 顶点。"""
    n = len(base_verts)
    vh = np.hstack([base_verts, np.ones((n, 1))])
    new_v = (T @ vh.T).T[:, :3]
    mesh.vertices = o3d.utility.Vector3dVector(new_v)


# ============================================================================
# 5. Open3D 初始化（预创建几何体，只更新顶点）
# ============================================================================

print("初始化 3D 可视化...")
vis = o3d.visualization.Visualizer()
vis.create_window(window_name="Face Ellipsoid — 3D", width=1280, height=960)

opt = vis.get_render_option()
opt.background_color = np.array([0.25, 0.25, 0.25])

# 面部椭球模板
MESH_FACE = o3d.geometry.TriangleMesh.create_sphere(radius=1.0, resolution=20)
BASE_FACE = np.asarray(MESH_FACE.vertices).copy()
MESH_FACE.paint_uniform_color([1.0, 0.65, 0.55])
MESH_FACE.compute_vertex_normals()

# 法向箭头模板
MESH_ARROW = o3d.geometry.TriangleMesh.create_arrow(
    cylinder_radius=8.0, cone_radius=16.0,
    cylinder_height=105.0, cone_height=45.0)
BASE_ARROW = np.asarray(MESH_ARROW.vertices).copy()
MESH_ARROW.paint_uniform_color([1.0, 0.15, 0.15])
MESH_ARROW.compute_vertex_normals()

# 面部中心小球
MESH_SPHERE = o3d.geometry.TriangleMesh.create_sphere(radius=10.0, resolution=8)
BASE_SPHERE = np.asarray(MESH_SPHERE.vertices).copy()
MESH_SPHERE.paint_uniform_color([1.0, 0.15, 0.15])
MESH_SPHERE.compute_vertex_normals()

# 面部 3D 点云（原始采样点，用于观察数据质量）
PCD_FACE = o3d.geometry.PointCloud()

# 肩膀连线 LineSet
LINE_SHOULDER = o3d.geometry.LineSet()
SPHERE_LS = o3d.geometry.TriangleMesh.create_sphere(radius=10.0, resolution=8)
SPHERE_LS.paint_uniform_color([0.0, 0.8, 1.0])
SPHERE_LS.compute_vertex_normals()
SPHERE_RS = o3d.geometry.TriangleMesh.create_sphere(radius=10.0, resolution=8)
SPHERE_RS.paint_uniform_color([0.0, 1.0, 0.6])
SPHERE_RS.compute_vertex_normals()

# 颈基点 + 躯干中点小球
SPHERE_NECK = o3d.geometry.TriangleMesh.create_sphere(radius=8.0, resolution=8)
SPHERE_NECK.paint_uniform_color([1.0, 0.5, 0.0])
SPHERE_NECK.compute_vertex_normals()
SPHERE_TORSO = o3d.geometry.TriangleMesh.create_sphere(radius=8.0, resolution=8)
SPHERE_TORSO.paint_uniform_color([1.0, 1.0, 0.0])
SPHERE_TORSO.compute_vertex_normals()

# 颈向量线 + 躯干线
LINE_NECK = o3d.geometry.LineSet()
LINE_TORSO = o3d.geometry.LineSet()

# 坐标轴
MESH_COORD = o3d.geometry.TriangleMesh.create_coordinate_frame(size=200)

vis.add_geometry(MESH_FACE)
vis.add_geometry(MESH_ARROW)
vis.add_geometry(MESH_SPHERE)
vis.add_geometry(PCD_FACE)
vis.add_geometry(LINE_SHOULDER)
vis.add_geometry(SPHERE_LS)
vis.add_geometry(SPHERE_RS)
vis.add_geometry(SPHERE_NECK)
vis.add_geometry(SPHERE_TORSO)
vis.add_geometry(LINE_NECK)
vis.add_geometry(LINE_TORSO)
vis.add_geometry(MESH_COORD)

# 初始视角
ctrl = vis.get_view_control()
ctrl.set_up([0, -1, 0])
ctrl.set_front([0, 0, 1])
ctrl.set_zoom(0.25)
ctrl.set_lookat([0, -100, 1000])

print("按 ESC 退出 | 鼠标操作 3D 视图")
print("=" * 60)

# ============================================================================
# 6. 主循环
# ============================================================================

cap = cv2.VideoCapture(0)
cap.set(cv2.CAP_PROP_FRAME_WIDTH,  3840)
cap.set(cv2.CAP_PROP_FRAME_HEIGHT, 1080)

last_center = None
last_normal = None
last_shoulder_pts = None   # 肩膀连线平滑
last_neck_pt = None        # 颈基点平滑
last_torso_pt = None       # 躯干中点平滑

while True:
    # ---- 6.1 双目图像 ----
    ret, frame = cap.read()
    if not ret:
        break

    mid = frame.shape[1] // 2
    left_raw  = frame[:, :mid]
    right_raw = frame[:, mid:]

    # ---- 6.2 校正 + 下采样 ----
    left_rect  = cv2.remap(left_raw,  map1_l, map2_l, cv2.INTER_LINEAR)
    right_rect = cv2.remap(right_raw, map1_r, map2_r, cv2.INTER_LINEAR)
    left_small  = cv2.resize(left_rect,  (DS_WIDTH, DS_HEIGHT))
    right_small = cv2.resize(right_rect, (DS_WIDTH, DS_HEIGHT))

    # ---- 6.3 深度图 ----
    grayL = cv2.cvtColor(left_small, cv2.COLOR_BGR2GRAY)
    grayR = cv2.cvtColor(right_small, cv2.COLOR_BGR2GRAY)
    grayL = cv2.GaussianBlur(grayL, (3, 3), 0)
    grayR = cv2.GaussianBlur(grayR, (3, 3), 0)

    disp_raw = stereo.compute(grayL, grayR).astype(np.float32) / 16.0
    disp_raw[disp_raw <= 0] = 1e-6
    disp = cv2.medianBlur(disp_raw.astype(np.float32), 5)

    depth = fx * baseline / disp
    depth[depth > DEPTH_MAX] = 0
    depth[depth < DEPTH_MIN] = 0

    # ---- 6.4 YOLO 姿态 ----
    results = model(left_small, verbose=False)
    has_pose = False
    keypoints = None
    if len(results) > 0 and results[0].keypoints is not None:
        kp = results[0].keypoints.data
        if kp.shape[0] > 0:
            keypoints = kp.cpu().numpy()[0]
            if np.any(keypoints[:, 2] > POSE_CONF):
                has_pose = True

    # ---- 6.5 肤色 mask ----
    skin = skin_mask_ycrcb(left_small)

    # ---- 6.6 面部建模 ----
    face_ok = False
    shoulder_ok = False
    neck_ok = False
    torso_ok = False

    if has_pose:
        roi = get_face_roi(keypoints, DS_HEIGHT, DS_WIDTH)
        if roi is not None:
            face_pts = extract_face_3d(depth, roi, skin, min_points=30)

            if face_pts is not None:
                center_pca, axes, radii_pca, normal = fit_ellipsoid_pca(face_pts)

                # 椭球尺寸从 ROI 推算（可靠且可见）
                cx_r, cy_r, fw_px, fh_px = roi
                mean_z = np.mean(face_pts[:, 2])
                fw_mm = fw_px * mean_z / fx
                fh_mm = fh_px * mean_z / fy
                fd_mm = min(fw_mm, fh_mm) * 0.5
                radii = np.array([fw_mm, fh_mm, max(fd_mm, 15.0)])

                # 时域平滑
                if last_center is not None:
                    center = last_center * 0.6 + center_pca * 0.4
                else:
                    center = center_pca
                if last_normal is not None:
                    if np.dot(normal, last_normal) < 0:
                        normal = -normal
                    normal = last_normal * 0.6 + normal * 0.4
                    normal /= np.linalg.norm(normal)

                last_center = center.copy()
                last_normal = normal.copy()

                # 更新椭球
                RS = axes @ np.diag(radii)
                Tf = np.eye(4); Tf[:3, :3] = RS; Tf[:3, 3] = center
                apply_transform(MESH_FACE, BASE_FACE, Tf)

                # 更新箭头
                Ra = rotation_z_to_dir(normal)
                Ta = np.eye(4); Ta[:3, :3] = Ra; Ta[:3, 3] = center
                apply_transform(MESH_ARROW, BASE_ARROW, Ta)

                # 更新小球
                Ts = np.eye(4); Ts[:3, 3] = center
                apply_transform(MESH_SPHERE, BASE_SPHERE, Ts)

                # 更新采样点云（显示原始数据质量）
                PCD_FACE.points = o3d.utility.Vector3dVector(face_pts)
                PCD_FACE.paint_uniform_color([0.0, 0.8, 1.0])

                face_ok = True

                print(f"[面部] 采样={len(face_pts)}  "
                      f"中心=({center[0]:.0f},{center[1]:.0f},{center[2]:.0f})mm  "
                      f"法向=({normal[0]:.2f},{normal[1]:.2f},{normal[2]:.2f})")

        # ---- 6.7 肩膀连线建模 ----
        if keypoints[IDX_LS, 2] > POSE_CONF and keypoints[IDX_RS, 2] > POSE_CONF:
            z_ls = robust_kp_depth(keypoints[IDX_LS, 0], keypoints[IDX_LS, 1], depth)
            z_rs = robust_kp_depth(keypoints[IDX_RS, 0], keypoints[IDX_RS, 1], depth)

            if z_ls is not None and z_rs is not None:
                # 左右肩 3D 点
                pts = []
                for kp, zv in [(keypoints[IDX_LS], z_ls), (keypoints[IDX_RS], z_rs)]:
                    pts.append(np.array([
                        (kp[0] - cx) * zv / fx,
                        (kp[1] - cy) * zv / fy,
                        zv
                    ]))

                # 2D 连线等分插值（每 5px 一个采样点，保证密度）
                px_dist = np.linalg.norm(keypoints[IDX_LS, :2] - keypoints[IDX_RS, :2])
                n_div = max(10, int(px_dist / 5))
                for i in range(1, n_div):
                    t = i / n_div
                    px = keypoints[IDX_LS, 0] + t * (keypoints[IDX_RS, 0] - keypoints[IDX_LS, 0])
                    py = keypoints[IDX_LS, 1] + t * (keypoints[IDX_RS, 1] - keypoints[IDX_LS, 1])
                    zm = robust_kp_depth(px, py, depth)
                    if zm is not None:
                        pts.insert(-1, np.array([
                            (px - cx) * zm / fx,
                            (py - cy) * zm / fy,
                            zm
                        ]))

                if len(pts) >= 3:
                    pts = np.array(pts)  # (N, 3)

                    # ---- 异常插值点剔除：深度不连续 = 被遮挡 ----
                    z_vals = pts[:, 2]
                    # 与左右邻居深度差 > 100mm 且 > 邻深的 20% → 标记为异常
                    good = np.ones(len(pts), dtype=bool)
                    for i in range(1, len(pts) - 1):
                        dz_l = abs(z_vals[i] - z_vals[i - 1])
                        dz_r = abs(z_vals[i] - z_vals[i + 1])
                        ref = min(z_vals[i - 1], z_vals[i + 1])
                        if dz_l > max(100, ref * 0.2) and dz_r > max(100, ref * 0.2):
                            good[i] = False
                    pts = pts[good]

                    if len(pts) >= 2:
                        # EMA 平滑
                        if last_shoulder_pts is not None and len(last_shoulder_pts) == len(pts):
                            pts = last_shoulder_pts * 0.5 + pts * 0.5
                        last_shoulder_pts = pts.copy()

                        # 更新 LineSet
                        lines = [[j, j + 1] for j in range(len(pts) - 1)]
                        LINE_SHOULDER.points = o3d.utility.Vector3dVector(pts)
                        LINE_SHOULDER.lines = o3d.utility.Vector2iVector(lines)
                        LINE_SHOULDER.paint_uniform_color([0.0, 1.0, 0.8])

                        # 端点小球
                        SPHERE_LS.translate(pts[0], relative=False)
                        SPHERE_RS.translate(pts[-1], relative=False)
                        shoulder_ok = True

                        print(f"[肩膀] {len(pts)}点  "
                              f"左=({pts[0,0]:.0f},{pts[0,1]:.0f},{pts[0,2]:.0f})mm  "
                              f"右=({pts[-1,0]:.0f},{pts[-1,1]:.0f},{pts[-1,2]:.0f})mm")

        # ---- 6.8 颈基点 + 姿态指标 ----
        neck_ok = False
        torso_ok = False

        if shoulder_ok and face_ok:
            shoulder_ends = np.asarray(LINE_SHOULDER.points)
            neck_pt = (shoulder_ends[0] + shoulder_ends[-1]) / 2.0

            if last_neck_pt is not None:
                neck_pt = last_neck_pt * 0.5 + neck_pt * 0.5
            last_neck_pt = neck_pt.copy()

            SPHERE_NECK.translate(neck_pt, relative=False)

            # 颈向量: 颈基点 → 面部中心（用于 3D 显示）
            line_pts_n = np.array([neck_pt, center])
            LINE_NECK.points = o3d.utility.Vector3dVector(line_pts_n)
            LINE_NECK.lines = o3d.utility.Vector2iVector([[0, 1]])
            LINE_NECK.paint_uniform_color([1.0, 0.5, 0.0])
            neck_ok = True

            # ---- 姿态指标（修正符号：正值=前伸/右偏） ----
            head_forward = neck_pt[2] - center[2]    # >0 = 头在颈前
            head_side    = center[0] - neck_pt[0]    # >0 = 头偏右

            # ---- 圆肩: 肩线中间 Z 比两端小 = 肩膀前卷 ----
            all_z = np.asarray(LINE_SHOULDER.points)[:, 2]
            z_ends_mean = (all_z[0] + all_z[-1]) / 2.0
            z_mid_min = np.min(all_z[1:-1]) if len(all_z) > 2 else z_ends_mean
            shoulder_roundness = z_ends_mean - z_mid_min

            # ---- 虚拟躯干点: 从颈基点沿 2D 向下走 1.2×肩宽 ----
            neck_2d = (keypoints[IDX_LS, :2] + keypoints[IDX_RS, :2]) / 2.0
            shoulder_w_px = np.linalg.norm(keypoints[IDX_LS, :2] - keypoints[IDX_RS, :2])
            virt_y = neck_2d[1] + shoulder_w_px * 1.2    # 向下走
            virt_x = neck_2d[0]
            z_virt = robust_kp_depth(virt_x, virt_y, depth)
            # 备选: 如果虚拟点深度无效，用颈基点 Z + 50mm 估算
            if z_virt is None:
                z_virt = neck_pt[2] + 50.0

            virt_3d = np.array([
                (virt_x - cx) * z_virt / fx,
                (virt_y - cy) * z_virt / fy,
                z_virt
            ])

            if last_torso_pt is not None:
                virt_3d = last_torso_pt * 0.5 + virt_3d * 0.5
            last_torso_pt = virt_3d.copy()

            SPHERE_TORSO.translate(virt_3d, relative=False)

            # 躯干向量: 虚拟躯干点 → 颈基点
            torso_vec = neck_pt - virt_3d
            line_pts_t = np.array([virt_3d, neck_pt])
            LINE_TORSO.points = o3d.utility.Vector3dVector(line_pts_t)
            LINE_TORSO.lines = o3d.utility.Vector2iVector([[0, 1]])
            LINE_TORSO.paint_uniform_color([1.0, 1.0, 0.0])
            torso_ok = True

            torso_len = np.linalg.norm(torso_vec)
            torso_lean = (np.arccos(np.clip(abs(torso_vec[1]) / max(torso_len, 1),
                                   -1, 1)) * 180 / np.pi) if torso_len > 0 else 0

            # ---- 驼背: 沿虚拟脊柱线检测上背部前凸 ----
            N_SPINE = 5
            spine_z_vals = []
            for i in range(N_SPINE):
                t = i / (N_SPINE - 1)
                px = neck_2d[0] + t * (virt_x - neck_2d[0])
                py = neck_2d[1] + t * (virt_y - neck_2d[1])
                zs = robust_kp_depth(px, py, depth) if t < 1.0 else z_virt
                if zs is not None:
                    spine_z_vals.append(zs)
            hunch_index = 0.0
            if len(spine_z_vals) >= 3:
                sz = np.array(spine_z_vals)
                z_line = np.linspace(sz[0], sz[-1], len(sz))
                dev = z_line - sz          # >0 = 实际更近相机
                hunch_index = np.max(dev[:len(sz)//2 + 1])

            print(f"[姿态] 头前伸={head_forward:.0f}mm  "
                  f"头侧偏={head_side:.0f}mm  "
                  f"躯干倾角={torso_lean:.0f}°  "
                  f"圆肩={shoulder_roundness:.0f}mm  "
                  f"驼背={hunch_index:.0f}mm")

    # ---- 未检测到 → 隐藏 ----
    if not face_ok:
        apply_transform(MESH_FACE, BASE_FACE, np.eye(4) * 0.001)
        apply_transform(MESH_ARROW, BASE_ARROW, np.eye(4) * 0.001)
        apply_transform(MESH_SPHERE, BASE_SPHERE, np.eye(4) * 0.001)
        PCD_FACE.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))
    if not shoulder_ok:
        LINE_SHOULDER.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))
        LINE_SHOULDER.lines = o3d.utility.Vector2iVector(np.zeros((0, 2), dtype=int))
        SPHERE_LS.translate([0, 0, 0], relative=False)
        SPHERE_RS.translate([0, 0, 0], relative=False)
    if not neck_ok:
        LINE_NECK.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))
        LINE_NECK.lines = o3d.utility.Vector2iVector(np.zeros((0, 2), dtype=int))
        SPHERE_NECK.translate([0, 0, 0], relative=False)
    if not torso_ok:
        LINE_TORSO.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))
        LINE_TORSO.lines = o3d.utility.Vector2iVector(np.zeros((0, 2), dtype=int))
        SPHERE_TORSO.translate([0, 0, 0], relative=False)

    vis.update_geometry(MESH_FACE)
    vis.update_geometry(MESH_ARROW)
    vis.update_geometry(MESH_SPHERE)
    vis.update_geometry(PCD_FACE)
    vis.update_geometry(LINE_SHOULDER)
    vis.update_geometry(SPHERE_LS)
    vis.update_geometry(SPHERE_RS)
    vis.update_geometry(SPHERE_NECK)
    vis.update_geometry(SPHERE_TORSO)
    vis.update_geometry(LINE_NECK)
    vis.update_geometry(LINE_TORSO)

    # ---- 6.7 2D 显示 ----
    # 深度图着色
    dshow = depth.copy(); dshow[dshow == 0] = DEPTH_MIN
    dn = np.clip((dshow - DEPTH_MIN) / (DEPTH_MAX - DEPTH_MIN), 0, 1)
    dcolor = cv2.applyColorMap((dn * 255).astype(np.uint8), cv2.COLORMAP_JET)
    dcolor[depth == 0] = [0, 0, 0]

    # 在左图上画面部 ROI + 肤色 mask + 肩膀
    display = left_small.copy()
    if has_pose and roi is not None:
        # 画面部关键点 0-4
        for i in range(5):
            if keypoints[i, 2] > POSE_CONF:
                cv2.circle(display, (int(keypoints[i, 0]), int(keypoints[i, 1])),
                           4, (0, 255, 0), -1)
        # 肤色 + 椭圆区域半透明
        cx_r, cy_r, fw_px, fh_px = roi
        yy_d, xx_d = np.ogrid[:DS_HEIGHT, :DS_WIDTH]
        ell = ((xx_d - cx_r) ** 2) / (fw_px ** 2) + ((yy_d - cy_r) ** 2) / (fh_px ** 2) <= 1.0
        overlay = ell & skin
        display[overlay] = (display[overlay] * 0.5 + np.array([0, 140, 200]) * 0.5).astype(np.uint8)

    # 画肩膀关键点 + 连线
    if has_pose:
        for i in [IDX_LS, IDX_RS, IDX_LH, IDX_RH]:
            if keypoints[i, 2] > POSE_CONF:
                cv2.circle(display, (int(keypoints[i, 0]), int(keypoints[i, 1])),
                           5, (0, 200, 255), -1)
        if keypoints[IDX_LS, 2] > POSE_CONF and keypoints[IDX_RS, 2] > POSE_CONF:
            cv2.line(display,
                     tuple(keypoints[IDX_LS, :2].astype(int)),
                     tuple(keypoints[IDX_RS, :2].astype(int)),
                     (0, 255, 200), 2)
        if keypoints[IDX_LH, 2] > POSE_CONF and keypoints[IDX_RH, 2] > POSE_CONF:
            cv2.line(display,
                     tuple(keypoints[IDX_LH, :2].astype(int)),
                     tuple(keypoints[IDX_RH, :2].astype(int)),
                     (0, 200, 255), 2)

    display = np.hstack([display, dcolor])
    cv2.putText(display, "Face ROI + Skin", (10, 20),
                cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 1)
    cv2.putText(display, "Depth", (DS_WIDTH + 10, 20),
                cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 1)
    cv2.imshow("Face Detection | Depth", display)

    # ---- 6.8 渲染 ----
    vis.poll_events()
    vis.update_renderer()

    if cv2.waitKey(1) & 0xFF == 27:
        break

cap.release()
cv2.destroyAllWindows()
vis.destroy_window()
print("退出。")

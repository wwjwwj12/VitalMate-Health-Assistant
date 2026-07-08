"""
实时显示双目姿态 3D 可视化
  接收 UDP: 面部平面(中心+法向量) + 肩膀插值点
  pip install open3d numpy
"""
import socket
import struct
import numpy as np
import open3d as o3d

UDP_IP = "0.0.0.0"
UDP_PORT = 12345

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind((UDP_IP, UDP_PORT))
sock.settimeout(0.5)
print(f"监听 UDP {UDP_PORT}...")

# ---- Open3D 初始化 ----
vis = o3d.visualization.Visualizer()
vis.create_window("Stereo 3D", 1280, 960)
opt = vis.get_render_option()
opt.background_color = np.array([0.2, 0.2, 0.2])
opt.point_size = 4.0

# 面部平面（三角形网格）
FACE_MESH = o3d.geometry.TriangleMesh.create_sphere(radius=1.0, resolution=4)
BASE_FACE = np.asarray(FACE_MESH.vertices).copy()
FACE_MESH.paint_uniform_color([0.0, 0.8, 1.0])
vis.add_geometry(FACE_MESH)

# 法向量箭头
ARROW = o3d.geometry.TriangleMesh.create_arrow(cylinder_radius=3, cone_radius=6,
    cylinder_height=80, cone_height=20)
BASE_ARROW = np.asarray(ARROW.vertices).copy()
ARROW.paint_uniform_color([1.0, 0.2, 0.2])
vis.add_geometry(ARROW)

# 面部中心小球
SPHERE = o3d.geometry.TriangleMesh.create_sphere(radius=8)
SPHERE.paint_uniform_color([1.0, 0.2, 0.2])
vis.add_geometry(SPHERE)

# 肩膀线
SHO_LINE = o3d.geometry.LineSet()
vis.add_geometry(SHO_LINE)

# 肩膀点
SHO_PCD = o3d.geometry.PointCloud()
SHO_PCD.paint_uniform_color([0.0, 1.0, 0.5])
vis.add_geometry(SHO_PCD)

# 坐标轴
COORD = o3d.geometry.TriangleMesh.create_coordinate_frame(size=100)
vis.add_geometry(COORD)

# 相机视角
ctrl = vis.get_view_control()
ctrl.set_up([0, -1, 0])
ctrl.set_front([0, 0, 1])
ctrl.set_lookat([0, 0, 1000])
ctrl.set_zoom(0.4)


def apply_transform(mesh, base_verts, T):
    """4x4 矩阵应用到 mesh 顶点"""
    n = len(base_verts)
    vh = np.hstack([base_verts, np.ones((n, 1))])
    mesh.vertices = o3d.utility.Vector3dVector((T @ vh.T).T[:, :3])


def rotation_z_to_dir(direction):
    """Z轴 → 目标方向的旋转矩阵"""
    z = np.array([0.0, 0.0, 1.0])
    v = np.cross(z, direction)
    s = np.linalg.norm(v)
    c = np.dot(z, direction)
    if s > 1e-10:
        vx = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
        return np.eye(3) + vx + vx @ vx * ((1 - c) / (s ** 2))
    return np.eye(3) if c > 0 else -np.eye(3)


def hide_geometry():
    apply_transform(FACE_MESH, BASE_FACE, np.eye(4) * 0.001)
    apply_transform(ARROW, BASE_ARROW, np.eye(4) * 0.001)
    SPHERE.vertices = o3d.utility.Vector3dVector(np.zeros((0, 3)))
    SHO_LINE.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))
    SHO_LINE.lines = o3d.utility.Vector2iVector(np.zeros((0, 2), dtype=np.int32))
    SHO_PCD.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))


print("开始接收，按 ESC 退出...")
while True:
    try:
        data, _ = sock.recvfrom(4096)
    except socket.timeout:
        vis.poll_events()
        vis.update_renderer()
        continue

    floats = struct.unpack(f"{len(data)//4}f", data)
    fa_valid = floats[0] > 0.5
    fa_ctr = np.array(floats[1:4])
    fa_nor = np.array(floats[4:7])
    sho_n = int(floats[7])
    sho_pts = np.array(floats[8:8 + sho_n * 3]).reshape(-1, 3)

    if fa_valid:
        # 面部平面（缩放椭球体表示）
        R = rotation_z_to_dir(fa_nor)
        scale = np.diag([80, 120, 20])
        T = np.eye(4)
        T[:3, :3] = R @ scale
        T[:3, 3] = fa_ctr
        apply_transform(FACE_MESH, BASE_FACE, T)

        # 法向量箭头
        Ta = np.eye(4)
        Ta[:3, :3] = R
        Ta[:3, 3] = fa_ctr
        apply_transform(ARROW, BASE_ARROW, Ta)

        # 中心点
        SPHERE.translate(fa_ctr, relative=False)

    # 肩膀线
    if sho_n >= 2:
        lines = [[i, i + 1] for i in range(sho_n - 1)]
        SHO_LINE.points = o3d.utility.Vector3dVector(sho_pts)
        SHO_LINE.lines = o3d.utility.Vector2iVector(lines)
        SHO_LINE.paint_uniform_color([0.0, 1.0, 0.5])
        SHO_PCD.points = o3d.utility.Vector3dVector(sho_pts)
    else:
        SHO_LINE.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))
        SHO_LINE.lines = o3d.utility.Vector2iVector(np.zeros((0, 2), dtype=np.int32))
        SHO_PCD.points = o3d.utility.Vector3dVector(np.zeros((0, 3)))

    vis.update_geometry(FACE_MESH)
    vis.update_geometry(ARROW)
    vis.update_geometry(SPHERE)
    vis.update_geometry(SHO_LINE)
    vis.update_geometry(SHO_PCD)

    vis.poll_events()
    vis.update_renderer()

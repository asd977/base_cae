import ctypes, subprocess, time, sys, os
from pathlib import Path

user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32

slider_dir = Path(r"C:\test\GEOCAE_20261128\集成快速测试_20261128\validation\external_entries\block_3d\SliderCase")
s_path = str(slider_dir).rstrip("\\") + "\\"
iiidir_content = f"'{s_path}'\n'1'\n'9.81 0.0 1'\n'D:\\NASGEWIN64\\'\n        0  IDEVICE\n           0  ILOG_GZKZR\n       0  ILOG_SOLVE\n'{s_path}'\n           8\n"
Path('D:/IIIDIR.DAT').write_text(iiidir_content, encoding='gbk')

exe = Path(r"C:\project\CAE\base_cae\build\Desktop_Qt_6_7_3_MSVC2022_64bit_Release\solver\FEMAnalysis\A0_FEMANALYSIS.exe")
print("Starting A0...")
p = subprocess.Popen([str(exe)], cwd=str(slider_dir))

def get_text(hwnd):
    buf = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(hwnd, buf, 512)
    return buf.value

time.sleep(1.0)
found_hwnds = []
def enum_cb(hwnd, lparam):
    if user32.IsWindowVisible(hwnd):
        title = get_text(hwnd)
        if title:
            found_hwnds.append((hwnd, title))
    return True

WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_int, ctypes.c_int)
user32.EnumWindows(WNDENUMPROC(enum_cb), 0)
for h, t in found_hwnds:
    if any(k in t for k in ["A0", "计算", "分析", "洞室", "块体", "有限元", "CAE", "对话框"]):
        print(f"Match Hwnd: {h}, Title: {t}")

p.kill()
print("Killed A0")

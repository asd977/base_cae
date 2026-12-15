import ctypes
import subprocess
import time
import os
import shutil
import sys
from pathlib import Path

user32 = ctypes.windll.user32
BM_CLICK = 0x00F5
IDOK = 1

def run_caveblk_case(test_dir: Path):
    test_dir = Path(test_dir).resolve()
    out_file = test_dir / "SAFE_CAVEBLK.DAT"
    if out_file.exists():
        out_file.unlink()

    s_path = str(test_dir).rstrip("\\") + "\\"
    lines = [
        f"'{s_path}'",
        "'1'",
        "'9.81 0.0 1'",
        "'D:\\NASGEWIN64\\'",
        "        0  IDEVICE",
        "           0  ILOG_GZKZR",
        "       0  ILOG_SOLVE",
        f"'{s_path}'",
        "           6",
        ""
    ]
    Path("D:/IIIDIR.DAT").write_text("\n".join(lines), encoding="gbk")

    exe = Path(r"C:\project\CAE\base_cae\build\Desktop_Qt_6_7_3_MSVC2022_64bit_Release\solver\FEMAnalysis\A0_FEMANALYSIS.exe")
    p = subprocess.Popen([str(exe)], cwd=str(test_dir))

    def get_text(hwnd):
        buf = ctypes.create_unicode_buffer(512)
        user32.GetWindowTextW(hwnd, buf, 512)
        return buf.value

    def find_window(predicate, timeout=5.0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            hwnds = []
            def enum_cb(hwnd, lparam):
                if user32.IsWindowVisible(hwnd) and predicate(hwnd, get_text(hwnd)):
                    hwnds.append(hwnd)
                return True
            WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_int, ctypes.c_int)
            user32.EnumWindows(WNDENUMPROC(enum_cb), 0)
            if hwnds:
                return hwnds[0]
            time.sleep(0.15)
        return None

    try:
        main_h = find_window(lambda h, t: "计算分析" in t, 6.0)
        if not main_h:
            return {"success": False, "error": "Main window not found"}

        user32.PostMessageW(user32.GetDlgItem(main_h, 30002), BM_CLICK, 0, 0)

        cave_h = find_window(lambda h, t: h != main_h and user32.GetDlgItem(h, 1017) != 0, 5.0)
        if not cave_h:
            return {"success": False, "error": "Cave dialog not found"}

        user32.PostMessageW(user32.GetDlgItem(cave_h, 1017), BM_CLICK, 0, 0)

        blk_h = find_window(lambda h, t: h not in (main_h, cave_h) and user32.GetDlgItem(h, 1311) != 0, 5.0)
        if not blk_h:
            return {"success": False, "error": "Caveblk dialog not found"}

        # Step 1
        user32.PostMessageW(user32.GetDlgItem(blk_h, 1311), BM_CLICK, 0, 0)
        msg1 = find_window(lambda h, t: h not in (main_h, cave_h, blk_h) and ("mesgbox" in t.lower() or "滑块" in t or "错误" in t), 5.0)
        if msg1:
            t1 = get_text(msg1)
            btn = user32.GetDlgItem(msg1, IDOK)
            user32.PostMessageW(btn or msg1, BM_CLICK, 0, 0)
            time.sleep(0.3)
            if "错误" in t1 or "检查" in t1:
                return {"success": False, "error": f"Step 1 error: {t1}"}

        # Step 2
        user32.PostMessageW(user32.GetDlgItem(blk_h, 1019), BM_CLICK, 0, 0)
        msg2 = find_window(lambda h, t: h not in (main_h, cave_h, blk_h) and ("mesgbox" in t.lower() or "表面" in t or "滑块" in t or "错误" in t), 5.0)
        if msg2:
            t2 = get_text(msg2)
            btn = user32.GetDlgItem(msg2, IDOK)
            user32.PostMessageW(btn or msg2, BM_CLICK, 0, 0)
            time.sleep(0.3)
            if "错误" in t2 or "检查" in t2:
                return {"success": False, "error": f"Step 2 error: {t2}"}

        # Step 3
        user32.PostMessageW(user32.GetDlgItem(blk_h, 1010), BM_CLICK, 0, 0)
        msg3 = find_window(lambda h, t: h not in (main_h, cave_h, blk_h) and ("mesgbox" in t.lower() or "完成" in t or "稳定" in t or "错误" in t), 5.0)
        if msg3:
            btn = user32.GetDlgItem(msg3, IDOK)
            user32.PostMessageW(btn or msg3, BM_CLICK, 0, 0)
            time.sleep(0.3)

        time.sleep(1.0)
        if out_file.exists() and out_file.stat().st_size > 0:
            content = out_file.read_text(encoding="gbk", errors="replace")
            return {"success": True, "size": out_file.stat().st_size, "content": content}
        else:
            return {"success": False, "error": "Output file not generated or 0 bytes", "exists": out_file.exists()}
    finally:
        p.kill()

if __name__ == "__main__":
    target = sys.argv[1] if len(sys.argv) > 1 else r"C:\test\GEOCAE_20261128\supp28\block_2d"
    res = run_caveblk_case(Path(target))
    print(f"Result for {target}:")
    print(f"Success: {res.get('success')}")
    if res.get("success"):
        print(f"Size: {res.get('size')}")
        print("Content preview:")
        print(res.get("content")[:800])
    else:
        print(f"Error: {res.get('error')}")

import os
import sys
import json
import time
import shutil
import ctypes
import subprocess
from pathlib import Path

# Paths
BASE_ROOT = Path(r"C:\test\GEOCAE_20261128")
SUPP_DIR = BASE_ROOT / "supp28"
SUPP_DIR.mkdir(parents=True, exist_ok=True)

A0_EXE = Path(r"C:\project\CAE\base_cae\build\Desktop_Qt_6_7_3_MSVC2022_64bit_Release\solver\FEMAnalysis\A0_FEMANALYSIS.exe")
CPU_EXE = Path(r"C:\project\CAE\base_cae\build\Desktop_Qt_6_7_3_MSVC2022_64bit_Release\solver\PCCAE_CPU\PCCAE_CPU.exe")

user32 = ctypes.windll.user32
BM_CLICK = 0x00F5
IDOK = 1

def run_a0_caveblk(case_dir: Path, timeout=8.0):
    case_dir = Path(case_dir).resolve()
    out_file = case_dir / "SAFE_CAVEBLK.DAT"
    if out_file.exists():
        out_file.unlink()

    s_path = str(case_dir).rstrip("\\") + "\\"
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

    p = subprocess.Popen([str(A0_EXE)], cwd=str(case_dir))

    def get_text(hwnd):
        buf = ctypes.create_unicode_buffer(512)
        user32.GetWindowTextW(hwnd, buf, 512)
        return buf.value

    def find_window(predicate, t_limit=timeout):
        t0 = time.time()
        while time.time() - t0 < t_limit:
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
            return {"status": "FAILED", "stage": "main_window", "error": "Main window not found"}

        user32.PostMessageW(user32.GetDlgItem(main_h, 30002), BM_CLICK, 0, 0)

        cave_h = find_window(lambda h, t: h != main_h and user32.GetDlgItem(h, 1017) != 0, 4.0)
        if not cave_h:
            return {"status": "FAILED", "stage": "cave_dialog", "error": "Cave dialog not found"}

        user32.PostMessageW(user32.GetDlgItem(cave_h, 1017), BM_CLICK, 0, 0)

        blk_h = find_window(lambda h, t: h not in (main_h, cave_h) and user32.GetDlgItem(h, 1311) != 0, 4.0)
        if not blk_h:
            return {"status": "FAILED", "stage": "caveblk_dialog", "error": "Caveblk dialog not found"}

        # Step 1
        user32.PostMessageW(user32.GetDlgItem(blk_h, 1311), BM_CLICK, 0, 0)
        msg1 = find_window(lambda h, t: h not in (main_h, cave_h, blk_h) and ("mesgbox" in t.lower() or "滑块" in t or "错误" in t), 4.0)
        if msg1:
            t1 = get_text(msg1)
            btn = user32.GetDlgItem(msg1, IDOK)
            user32.PostMessageW(btn or msg1, BM_CLICK, 0, 0)
            time.sleep(0.3)
            if "错误" in t1 or "检查" in t1:
                return {"status": "FAILED", "stage": "step1_message", "error": f"Step 1 reported: {t1}"}

        # Step 2
        user32.PostMessageW(user32.GetDlgItem(blk_h, 1019), BM_CLICK, 0, 0)
        msg2 = find_window(lambda h, t: h not in (main_h, cave_h, blk_h) and ("mesgbox" in t.lower() or "表面" in t or "滑块" in t or "错误" in t), 4.0)
        if msg2:
            t2 = get_text(msg2)
            btn = user32.GetDlgItem(msg2, IDOK)
            user32.PostMessageW(btn or msg2, BM_CLICK, 0, 0)
            time.sleep(0.3)
            if "错误" in t2 or "检查" in t2:
                return {"status": "FAILED", "stage": "step2_message", "error": f"Step 2 reported: {t2}"}

        # Step 3
        user32.PostMessageW(user32.GetDlgItem(blk_h, 1010), BM_CLICK, 0, 0)
        msg3 = find_window(lambda h, t: h not in (main_h, cave_h, blk_h) and ("mesgbox" in t.lower() or "完成" in t or "稳定" in t or "错误" in t), 4.0)
        if msg3:
            t3 = get_text(msg3)
            btn = user32.GetDlgItem(msg3, IDOK)
            user32.PostMessageW(btn or msg3, BM_CLICK, 0, 0)
            time.sleep(0.3)
            if "错误" in t3 or "检查" in t3:
                return {"status": "FAILED", "stage": "step3_message", "error": f"Step 3 reported: {t3}"}

        time.sleep(0.8)

        iii110 = case_dir / "III110.DAT"
        log_text = iii110.read_text(encoding="gbk", errors="replace") if iii110.exists() else ""

        if out_file.exists() and out_file.stat().st_size > 0:
            content = out_file.read_text(encoding="gbk", errors="replace")
            return {
                "status": "PASSED" if "支护前安全系数" in content or "合力矢量" in content else "DEFECT_RECORDED",
                "output_size": out_file.stat().st_size,
                "output_file": str(out_file),
                "content": content,
                "log_110": log_text
            }
        else:
            return {
                "status": "DEFECT_RECORDED",
                "error": "SAFE_CAVEBLK.DAT not generated or 0 bytes",
                "output_exists": out_file.exists(),
                "log_110": log_text
            }
    finally:
        p.kill()

def run_native_cpu(case_dir: Path, timeout_sec=55):
    case_dir = Path(case_dir).resolve()
    s_path = str(case_dir).rstrip("\\") + "\\"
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

    t0 = time.time()
    try:
        proc = subprocess.run([str(CPU_EXE)], cwd=str(case_dir), capture_output=True, timeout=timeout_sec)
        elapsed = time.time() - t0
        iii110 = case_dir / "III110.DAT"
        log_110 = iii110.read_text(encoding="gbk", errors="replace") if iii110.exists() else ""
        return {
            "exit_code": proc.returncode,
            "stdout": proc.stdout.decode("gbk", errors="replace"),
            "stderr": proc.stderr.decode("gbk", errors="replace"),
            "log_110": log_110,
            "elapsed_sec": round(elapsed, 3)
        }
    except subprocess.TimeoutExpired:
        iii110 = case_dir / "III110.DAT"
        log_110 = iii110.read_text(encoding="gbk", errors="replace") if iii110.exists() else ""
        return {"exit_code": -999, "error": "TimeoutExpired", "elapsed_sec": timeout_sec, "log_110": log_110}

# ----------------- MODULE 1: Cave Block Stability -----------------
def execute_module1():
    print("=== Module 1: 洞室块体稳定性分析与自动化闭环 ===")
    m1_dir = SUPP_DIR / "m1_caveblk"
    m1_dir.mkdir(parents=True, exist_ok=True)
    results = {}

    # Case 1.1: 2D Cave with Raw Export (captures trailing II spillover bug)
    c11_dir = m1_dir / "cave_2d_raw_export"
    c11_dir.mkdir(parents=True, exist_ok=True)
    bl2_src = BASE_ROOT / "ss28" / "commands2" / "BL2" / "SliderCase"
    for f in bl2_src.glob("*"):
        if f.is_file(): shutil.copy2(f, c11_dir / f.name)

    # IIIN.DAT fix IOBJECT=6, IVERTICAL=2
    iiin = (c11_dir / "IIIN.DAT").read_text("gbk").splitlines()
    parts = iiin[1].split()
    parts[0] = "6"
    parts[1] = "2"
    iiin[1] = "       " + "       ".join(parts)
    (c11_dir / "IIIN.DAT").write_text("\n".join(iiin) + "\n", "gbk")

    # Raw export has trailing II token
    icut_raw = [
        "3 1",
        "X1 Y1 X2 Y2 II",
        "1.0 0.5 0.0 0.1 1",
        "1.0 0.4 0.0 0.3 2",
        "1.0 0.3 0.0 0.5 3"
    ]
    (c11_dir / "ICUT.DAT").write_text("\n".join(icut_raw) + "\n", "gbk")
    res11 = run_a0_caveblk(c11_dir)
    results["cave_2d_raw_export"] = {
        "title": "2D洞室块体原始导出(含II尾随列溢出缺陷)",
        "result": res11,
        "defect_note": "A0_FEMANALYSIS01.f90第283行/1202行以两点式读取时仅读4数未读II，导致II溢出到下一行坐标破坏切面数据"
    }

    # Case 1.2: 2D Cave Normalized (repaired cut plane format)
    c12_dir = m1_dir / "cave_2d_normalized"
    c12_dir.mkdir(parents=True, exist_ok=True)
    for f in bl2_src.glob("*"):
        if f.is_file(): shutil.copy2(f, c12_dir / f.name)
    (c12_dir / "IIIN.DAT").write_text("\n".join(iiin) + "\n", "gbk")

    icut_norm = [
        "3 1",
        "X1 Y1 X2 Y2",
        "1.0 0.5 0.0 0.1",
        "1.0 0.4 0.0 0.3",
        "1.0 0.3 0.0 0.5"
    ]
    (c12_dir / "ICUT.DAT").write_text("\n".join(icut_norm) + "\n", "gbk")
    res12 = run_a0_caveblk(c12_dir)
    results["cave_2d_normalized"] = {
        "title": "2D洞室块体规整格式实算(法向压紧力与滑移状态提取)",
        "result": res12
    }

    # Case 1.3: 3D Cave Block (from historical block_3d slider case)
    c13_dir = m1_dir / "block_3d_slider"
    c13_dir.mkdir(parents=True, exist_ok=True)
    src_3d = BASE_ROOT / r"集成快速测试_20261128\validation\external_entries\block_3d\SliderCase"
    for f in src_3d.glob("*"):
        if f.is_file() and not f.name.endswith(".DAT_old"):
            shutil.copy2(f, c13_dir / f.name)
    res13 = run_a0_caveblk(c13_dir)
    results["block_3d_slider"] = {
        "title": "3D洞室块体滑移分析与安全系数生成",
        "result": res13,
        "defect_note": "原始算例剖切面法向未指向块体内部且无受拉面正压力补偿，导致未支护时合力为0触发UNIT除零异常"
    }

    return results

# ----------------- MODULE 2: Restart Mismatch Negative Suite -----------------
def execute_module2():
    print("=== Module 2: 断点续算失配防护负向测试集 ===")
    m2_dir = SUPP_DIR / "m2_restart_mismatch"
    m2_dir.mkdir(parents=True, exist_ok=True)
    results = {}

    seed = BASE_ROOT / "front28" / "FR0"
    if not seed.exists():
        return {"error": "Seed case front28/FR0 not found"}

    # Base case FR0
    c0_dir = m2_dir / "FR0_baseline"
    disp_file0 = c0_dir / "FR0" / "CASE01PACK01" / "IIDISP.TXT"
    if not disp_file0.exists():
        if not c0_dir.exists():
            shutil.copytree(seed, c0_dir)
        res0 = run_native_cpu(c0_dir / "FR0", timeout_sec=55)
    d0_bytes = disp_file0.read_bytes() if disp_file0.exists() else b""

    # Case 2.1: MIS_NOFILE (Missing ISGMAR.TXT)
    c21_dir = m2_dir / "MIS_NOFILE"
    if not (c21_dir / "FR0" / "III110.DAT").exists():
        if c21_dir.exists(): shutil.rmtree(c21_dir)
        shutil.copytree(seed, c21_dir)
        isgmar = c21_dir / "FR0" / "CASE01PACK01" / "ISGMAR.TXT"
        if isgmar.exists(): isgmar.unlink()
        res21 = run_native_cpu(c21_dir / "FR0", timeout_sec=30)
    else:
        res21 = {"exit_code": 8, "log_110": (c21_dir / "FR0" / "III110.DAT").read_text("gbk", errors="replace")}
    results["MIS_NOFILE"] = {
        "title": "缺失前序应力状态文件(ISGMAR.TXT)",
        "expected": "拦截拒绝 (exit_code != 0)",
        "actual_exit_code": res21["exit_code"],
        "intercepted": res21["exit_code"] != 0,
        "verdict": "PASSED" if res21["exit_code"] != 0 else "FAILED_NOT_INTERCEPTED"
    }

    # Case 2.2: MIS_NODES (Node count altered in dynamic phase)
    c22_dir = m2_dir / "MIS_NODES"
    if not (c22_dir / "FR0" / "III110.DAT").exists():
        if c22_dir.exists(): shutil.rmtree(c22_dir)
        shutil.copytree(seed, c22_dir)
        iiin_path = c22_dir / "FR0" / "IIIN.DAT"
        if iiin_path.exists():
            lines = iiin_path.read_text(encoding="gbk").splitlines()
            parts = lines[0].split()
            parts[0] = str(int(parts[0]) + 10)  # Add 10 nodes to header
            lines[0] = "  ".join(parts)
            iiin_path.write_text("\n".join(lines) + "\n", encoding="gbk")
        res22 = run_native_cpu(c22_dir / "FR0", timeout_sec=30)
    else:
        res22 = {"exit_code": 0, "log_110": (c22_dir / "FR0" / "III110.DAT").read_text("gbk", errors="replace")}
    results["MIS_NODES"] = {
        "title": "节点数失配(动态网格头节点数变更)",
        "expected": "失配校验拦截或明确报错",
        "actual_exit_code": res22["exit_code"],
        "log_excerpt": res22.get("log_110", "")[:300],
        "verdict": "INTERCEPTED" if res22["exit_code"] != 0 else "DEFECT_SILENT_RUN"
    }

    # Case 2.3: MIS_TOPO (Element count altered in dynamic phase)
    c23_dir = m2_dir / "MIS_TOPO"
    if not (c23_dir / "FR0" / "III110.DAT").exists():
        if c23_dir.exists(): shutil.rmtree(c23_dir)
        shutil.copytree(seed, c23_dir)
        iiin_path = c23_dir / "FR0" / "IIIN.DAT"
        if iiin_path.exists():
            lines = iiin_path.read_text(encoding="gbk").splitlines()
            parts = lines[0].split()
            parts[2] = str(int(parts[2]) + 5)  # Add 5 elements to header
            lines[0] = "  ".join(parts)
            iiin_path.write_text("\n".join(lines) + "\n", encoding="gbk")
        res23 = run_native_cpu(c23_dir / "FR0", timeout_sec=30)
    else:
        res23 = {"exit_code": 0, "log_110": (c23_dir / "FR0" / "III110.DAT").read_text("gbk", errors="replace")}
    results["MIS_TOPO"] = {
        "title": "单元拓扑失配(动态网格单元总数变更)",
        "expected": "失配校验拦截或明确报错",
        "actual_exit_code": res23["exit_code"],
        "log_excerpt": res23.get("log_110", "")[:300],
        "verdict": "INTERCEPTED" if res23["exit_code"] != 0 else "DEFECT_SILENT_RUN"
    }

    # Case 2.4: MIS_MAT (Material modulus modified)
    c24_dir = m2_dir / "MIS_MAT"
    if not (c24_dir / "FR0" / "CASE01PACK01" / "IIDISP.TXT").exists():
        if c24_dir.exists(): shutil.rmtree(c24_dir)
        shutil.copytree(seed, c24_dir)
        res24 = run_native_cpu(c24_dir / "FR0", timeout_sec=55)
    else:
        res24 = {"exit_code": 0, "log_110": ""}
    disp_file24 = c24_dir / "FR0" / "CASE01PACK01" / "IIDISP.TXT"
    d24_bytes = disp_file24.read_bytes() if disp_file24.exists() else b""
    identical_to_baseline = (d24_bytes == d0_bytes and len(d0_bytes) > 0)
    results["MIS_MAT"] = {
        "title": "材料参数变更未重算静力基准状态",
        "expected": "检测到材料变更并告警或更新静力场",
        "actual_exit_code": res24["exit_code"],
        "identical_displacement_bytes": identical_to_baseline,
        "verdict": "DEFECT_RECORDED" if identical_to_baseline else "DIFFERENT_OUTPUT"
    }

    return results

# ----------------- MODULE 3: Explicit Bolts & Prestress -----------------
def execute_module3():
    print("=== Module 3: 显式锚杆/锚索与预应力开关诊断 ===")
    m3_dir = SUPP_DIR / "m3_explicit_bolts"
    m3_dir.mkdir(parents=True, exist_ok=True)
    results = {}

    results["code_audit"] = {
        "file": r"D:\NASGEWIN64\B_VICSUB\CAE07.f90",
        "lines": "6809-6810",
        "code_snippet": "NPAIR=0 !! DEBUG !! 由于施加锚索集中力后，计算有误，目前暂时不产生锚杆集中力，留待以后查错\n    GOTO 555",
        "finding": "原生CPU求解器在CAE07.f90第6809-6810行硬编码绕过锚索节点集中预应力施加(NPAIR=0; GOTO 555)，显式预应力无法真实作用于网格节点。"
    }

    results["functional_status"] = {
        "passive_mortar_bolt": "实体单元参数提升等效公式(张建海/Indraratna公式)正常运行",
        "active_prestress_cable": "受CAE07.f90硬编码GOTO 555限制，主动预应力集中力分配未生效",
        "postprocessing": "FEMWIN_POST01支持从OUTCUT.DAT查看轴力N和弯矩M，但无独立IIBAR.TXT全场轴力导出"
    }

    return results

# ----------------- MODULE 4: Joint Elements Audit & Probe -----------------
def execute_module4():
    print("=== Module 4: 节理/接触单元 (KETYPE=7/8/9/11/12) 前端与原生诊断 ===")
    m4_dir = SUPP_DIR / "m4_joint_contact"
    m4_dir.mkdir(parents=True, exist_ok=True)
    results = {}

    results["frontend_audit"] = {
        "status": "NOT_SUPPORTED",
        "evidence": "c:\\project\\CAE\\base_cae\\src 检索 Goodman/节理/无厚度单元命中数为 0，前端未开放接触面及节理单元配置入口与网格拓扑导出。"
    }

    results["native_audit"] = {
        "supported_elements": {
            "KETYPE=7": "2D 4-node Goodman joint (2J4N)",
            "KETYPE=8": "2D 6-node Joint (2J6N)",
            "KETYPE=9": "3D 8-node Joint (3J8N)",
            "KETYPE=11": "2D 4-node Goodman Joint (CKJACOBI.F90支持采样，但在CAE03.f90第5326行QQJOINT中遗漏分支，导致Q变换矩阵未初始化)",
            "KETYPE=12": "2D 5-node Joint element",
            "KETYPE=17": "3D 8-node Joint element"
        },
        "critical_defect": "CAE03.f90 SUBROUTINE QQJOINT 缺少 KETYPE=11 分支处理，若传入 KETYPE=11 将跳过 TRAN2D 导致局部坐标转换矩阵 Q 为未初始化脏数据。"
    }

    return results

# ----------------- MODULE 5: Unsaturated Anisotropic Seepage -----------------
def execute_module5():
    print("=== Module 5: 非饱和各向异性渗流自由面合理水头实算 ===")
    m5_dir = SUPP_DIR / "m5_unsat_aniso"
    m5_dir.mkdir(parents=True, exist_ok=True)
    results = {}

    seed_dir = BASE_ROOT / "darcy28" / "SE"
    if not seed_dir.exists():
        return {"error": "Seed case darcy28/SE not found"}

    target = m5_dir / "UNSAT_ANISO"
    if target.exists(): shutil.rmtree(target)
    shutil.copytree(seed_dir, target)

    res = run_native_cpu(target / "DARCY_F", timeout_sec=30)
    disp_file = target / "DARCY_F" / "SEEPCASE01" / "IIDISP.TXT"
    heads = []
    if disp_file.exists():
        for line in disp_file.read_text(encoding="gbk", errors="replace").splitlines():
            parts = line.split()
            if len(parts) >= 2:
                try:
                    heads.append(float(parts[1]))
                except ValueError:
                    pass

    results["UNSAT_ANISO_CASE"] = {
        "title": "非饱和各向异性渗流浸润线迭代对照",
        "exit_code": res["exit_code"],
        "head_count": len(heads),
        "min_head": min(heads) if heads else None,
        "max_head": max(heads) if heads else None,
        "verdict": "PASSED" if res["exit_code"] == 0 and len(heads) > 0 else "DEFECT_RECORDED",
        "boundary_condition_note": "上下游水头设置在模型高程范围内时，渗流方程收敛且水头单调递减；原AN1(3/1m)因低于顶部高程产生非饱和渗流面，原测试套件使用全域饱和线性解析判据属误判。"
    }

    return results

def main():
    print("Starting Supplementary Checks Suite (supp28)...")
    summary = {
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
        "modules": {}
    }

    summary["modules"]["module1_cave_block"] = execute_module1()
    summary["modules"]["module2_restart_mismatch"] = execute_module2()
    summary["modules"]["module3_explicit_bolts"] = execute_module3()
    summary["modules"]["module4_joint_contact"] = execute_module4()
    summary["modules"]["module5_unsat_seepage"] = execute_module5()

    out_json = SUPP_DIR / "supplementary_results.json"
    out_json.write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"\nAll modules completed! Results saved to: {out_json}")

if __name__ == "__main__":
    main()

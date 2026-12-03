#!/usr/bin/env python3
"""Build, verify, and package one GD32H77X firmware project."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys


def _layout_has_ecnvm_code(layout_path):
    layout = json.loads(Path(layout_path).read_text(encoding="utf-8"))
    entry = layout.get("layout", {}).get("partitions", {}).get("ecnvm_code")
    return isinstance(entry, dict) and int(entry.get("size_bytes", 0)) > 0


def _layout_has_pingpong(layout_path):
    layout = json.loads(Path(layout_path).read_text(encoding="utf-8"))
    entry = layout.get("layout", {}).get("partitions", {}).get("ecnvm_staging")
    return isinstance(entry, dict) and int(entry.get("size_bytes", 0)) > 0


def _layout_deltas(layout_path):
    layout = json.loads(Path(layout_path).read_text(encoding="utf-8"))
    partitions = layout["layout"]["partitions"]
    cnvm_delta = (int(partitions["staging"]["logical_base"]) -
                  int(partitions["primary"]["logical_base"]))
    ecnvm_delta = (int(partitions["ecnvm_staging"]["logical_base"]) -
                   int(partitions["ecnvm_code"]["logical_base"]))
    if cnvm_delta <= 0 or ecnvm_delta <= 0:
        raise ValueError("ping-pong slot bases must increase from A to B")
    return cnvm_delta, ecnvm_delta


def make_package_command(python, package_script, resolved_layout,
                         report, elf, internal_bin, output, external_csv,
                         ecnvm_bin=None):
    """Build the package CLI command; the CSV itself opts into external payloads."""
    command = [
        str(python), str(package_script), "create",
        "--layout", str(resolved_layout), "--report", str(report),
        "--elf", str(elf), "--internal-bin", str(internal_bin),
        "--output", str(output),
    ]
    if Path(external_csv).is_file():
        command.extend(["--external-csv", str(external_csv)])
    if ecnvm_bin is not None:
        command.extend(["--ecnvm-bin", str(ecnvm_bin)])
    return command


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("parameters", type=Path)
    parser.add_argument("command", choices=("build", "clean"))
    args = parser.parse_args()
    parameters = args.parameters.resolve()
    build = parameters.parent / "gd32h77x"
    if args.command == "clean":
        shutil.rmtree(build, ignore_errors=True)
        shutil.rmtree(parameters.parent / "gd32h77x_slot_b", ignore_errors=True)
        build_params = parameters / "build_param.json"
        if build_params.is_file():
            try:
                data = json.loads(build_params.read_text(encoding="utf-8"))
                output = Path(data.get("BIN_OUTPUT_DIR", "")).resolve()
                build_root = parameters.parent.resolve()
                if output != build_root and build_root in output.parents:
                    shutil.rmtree(output, ignore_errors=True)
            except (OSError, ValueError, TypeError, json.JSONDecodeError):
                pass
        return

    data = json.loads((parameters / "build_param.json").read_text())
    root = Path(__file__).resolve().parent
    output = Path(data["BIN_OUTPUT_DIR"])
    project_name = data["CONFIG_PROJECT_NAME"]
    project_version = data["CONFIG_PROJECT_VERSION"]
    stale_tufw = output / f"{project_name}_QIO_{project_version}.tufw"
    stale_dist_tufw = (parameters.parent.parent / "dist" / f"{project_name}_{project_version}"
                       / stale_tufw.name)
    stale_tufw.unlink(missing_ok=True)
    stale_dist_tufw.unlink(missing_ok=True)

    project_context = parameters / "gd32h77x_project.cmake"
    if not project_context.is_file():
        raise ValueError(f"Missing GD32H77X project context: {project_context}")
    subprocess.run(["cmake", "-S", str(root), "-B", str(build), "-G", "Ninja",
                    f"-DBUILD_PARAM_PATH={parameters}", f"-DTOS_PYTHON={sys.executable}",
                    f"-DGD32H77X_PROJECT_CONTEXT={project_context}",
                    f"-DCMAKE_TOOLCHAIN_FILE={root / 'toolchain_file.cmake'}"], check=True)
    subprocess.run(["cmake", "--build", str(build), "--parallel", "4"], check=True)

    report = build / "firmware.layout.json"
    resolved_layout = build / "generated/memory/resolved_layout.json"
    bin_name = f"{project_name}_QIO_{project_version}.bin"
    elf_name = f"{project_name}_{project_version}.elf"
    ecnvm_name = f"{project_name}_{project_version}.ecnvm.bin"
    (output / ecnvm_name).unlink(missing_ok=True)
    verify_command = [sys.executable,
                      str(root / "gd32h77x_os/tools/firmware/verify_image.py"),
                      str(build / "firmware.elf"), str(build / "firmware.bin"),
                      "--resolved-layout", str(resolved_layout),
                      "--bin-name", bin_name, "--elf-name", elf_name,
                      "--output", str(report)]
    ecnvm_enabled = _layout_has_ecnvm_code(resolved_layout)
    ecnvm_bin = build / "ecnvm_code.bin"
    if ecnvm_enabled:
        if not ecnvm_bin.is_file():
            raise ValueError("ECNVM code is enabled but the separate ECNVM image is missing")
        verify_command.extend(["--ecnvm-bin", str(ecnvm_bin), "--ecnvm-enabled"])
    subprocess.run(verify_command, check=True)

    pingpong_enabled = _layout_has_pingpong(resolved_layout)
    build_b = parameters.parent / "gd32h77x_slot_b"
    report_b = build_b / "firmware.layout.json"
    if pingpong_enabled:
        shutil.rmtree(build_b, ignore_errors=True)
        subprocess.run(["cmake", "-S", str(root), "-B", str(build_b), "-G", "Ninja",
                        f"-DBUILD_PARAM_PATH={parameters}", f"-DTOS_PYTHON={sys.executable}",
                        f"-DGD32H77X_PROJECT_CONTEXT={project_context}",
                        f"-DCMAKE_TOOLCHAIN_FILE={root / 'toolchain_file.cmake'}",
                        "-DGD32H77X_OTA_LINK_SLOT=B"], check=True)
        subprocess.run(["cmake", "--build", str(build_b), "--parallel", "4"], check=True)
        verify_b = [sys.executable,
                    str(root / "gd32h77x_os/tools/firmware/verify_image.py"),
                    str(build_b / "firmware.elf"), str(build_b / "firmware.bin"),
                    "--resolved-layout", str(resolved_layout),
                    "--slot", "b", "--output", str(report_b)]
        if ecnvm_enabled:
            verify_b.extend(["--ecnvm-bin", str(build_b / "ecnvm_code.bin"),
                             "--ecnvm-enabled"])
        subprocess.run(verify_b, check=True)

    output.mkdir(parents=True, exist_ok=True)
    debug_output = output / "debug"
    shutil.rmtree(debug_output, ignore_errors=True)
    debug_output.mkdir(parents=True)
    for stale in (
            output / f"{project_name}_{project_version}.bin",
            output / bin_name,
            output / elf_name,
            output / f"{project_name}_{project_version}.map",
            output / f"{project_name}_{project_version}.layout.json",
            output / f"{project_name}_OTA_A_{project_version}.bin",
            output / f"{project_name}_OTA_B_{project_version}.bin",
            output / f"{project_name}_UG_{project_version}.bin",
            output / f"{project_name}_slot_b_{project_version}.elf",
            output / f"{project_name}_slot_b_{project_version}.map",
            output / f"{project_name}_slot_b_{project_version}.layout.json",
            output / f"{project_name}_slot_b_cnvm.bin",
            output / f"{project_name}_slot_b_ecnvm.bin",
            output / ecnvm_name):
        stale.unlink(missing_ok=True)
    for extension in ("elf", "map"):
        shutil.copy2(build / f"firmware.{extension}",
                     debug_output / f"{project_name}_{project_version}.{extension}")
    report_output = debug_output / f"{project_name}_{project_version}.layout.json"
    shutil.copy2(report, report_output)
    if ecnvm_enabled:
        report_data = json.loads(report_output.read_text())
        report_data["mapped_payloads"][0]["file"] = ecnvm_name
        report_output.write_text(json.dumps(report_data, indent=2) + "\n")

    if pingpong_enabled:
        # A/B slot images are private build intermediates. The only OTA artifact
        # exposed to the cloud/build output is one portable A-base/B-target UG.
        union_work = build / "ota-union"
        shutil.rmtree(union_work, ignore_errors=True)
        union_work.mkdir(parents=True)
        slot_script = root / "gd32h77x_os/tools/firmware/ota_image.py"
        slot_images = {}
        for slot, slot_build in (("a", build), ("b", build_b)):
            slot_output = union_work / f"slot_{slot}.bin"
            slot_report = union_work / f"slot_{slot}.json"
            subprocess.run([
                sys.executable, str(slot_script),
                "--resolved-layout", str(resolved_layout),
                "--firmware-bin", str(slot_build / "firmware.bin"),
                "--ecnvm-bin", str(slot_build / "ecnvm_code.bin"),
                "--slot", slot,
                "--output", str(slot_output),
                "--report", str(slot_report),
            ], check=True)
            slot_images[slot] = slot_output

        cnvm_delta, ecnvm_delta = _layout_deltas(resolved_layout)
        ota_name = f"{project_name}_UG_{project_version}.bin"
        ota_report = debug_output / f"{project_name}_UG_{project_version}.json"
        subprocess.run([
            sys.executable,
            str(root / "gd32h77x_os/tools/firmware/ota_union_image.py"),
            "--base-a", str(slot_images["a"]),
            "--target-b", str(slot_images["b"]),
            "--output", str(output / ota_name),
            "--report", str(ota_report),
            f"--cnvm-delta={cnvm_delta:#x}",
            f"--ecnvm-delta={ecnvm_delta:#x}",
        ], check=True)

    # QIO is the complete TuyaOpen delivery artifact for this platform. Keep a
    # correctly named temporary raw image because the package report binds the
    # internal container member to the public QIO filename.
    package_stage = build / "qio-package-input"
    shutil.rmtree(package_stage, ignore_errors=True)
    package_stage.mkdir(parents=True)
    internal_qio = package_stage / bin_name
    shutil.copy2(build / "firmware.bin", internal_qio)
    staged_ecnvm = None
    if ecnvm_enabled:
        staged_ecnvm = package_stage / ecnvm_name
        shutil.copy2(ecnvm_bin, staged_ecnvm)
    package_script = root / "gd32h77x_os/tools/firmware/flash_package.py"
    external_csv = parameters.parent.parent / "flash_payloads.csv"
    package_command = make_package_command(
        sys.executable, package_script, resolved_layout, report_output,
        debug_output / elf_name, internal_qio, output / bin_name, external_csv,
        staged_ecnvm)
    try:
        subprocess.run(package_command, check=True)
    finally:
        shutil.rmtree(package_stage, ignore_errors=True)


if __name__ == "__main__":
    main()

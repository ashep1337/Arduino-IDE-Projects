"""Run host regression tests and the ESP32-S3/16 MB/OPI compile."""
from pathlib import Path
import argparse
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("--pcb-project", type=Path, help="Also compare GPIOs to exported KiCad netlist")
parser.add_argument("--build-path", type=Path, default=Path("/tmp/opencode/esp32-mp3-pcb-build"))
parser.add_argument("--skip-compile", action="store_true")
args = parser.parse_args()
env = os.environ.copy()
if args.pcb_project:
    env["SOUNDMACHINE_PCB_PROJECT"] = str(args.pcb_project.resolve())
failures = []
for test in sorted((root / "tests").glob("test_*.py")):
    print(f"\n== {test.name} ==", flush=True)
    if subprocess.run([sys.executable, str(test)], cwd=root, env=env).returncode:
        failures.append(test.name)
with tempfile.TemporaryDirectory(prefix="pcb-controls-") as directory:
    binary = Path(directory) / "controls"
    result = subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                             str(root / "tests/test_controls.cpp"), "-o", str(binary)])
    if result.returncode or subprocess.run([str(binary)]).returncode:
        failures.append("test_controls.cpp")
if not args.skip_compile:
    fqbn = ("esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,CPUFreq=240,"
            "FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,"
            "PSRAM=opi,EraseFlash=none")
    if subprocess.run(["arduino-cli", "compile", "--fqbn", fqbn,
                       "--build-path", str(args.build_path), str(root)]).returncode:
        failures.append("ESP32-S3 compile")
print("\nFAIL: " + ", ".join(failures) if failures else "\nPASS: all requested firmware checks")
sys.exit(bool(failures))

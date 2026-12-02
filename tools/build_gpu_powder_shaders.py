#!/usr/bin/env python3
"""Compile the optional GPU Powder Lab compute assets before Android packaging."""
import argparse
from pathlib import Path
import shutil
import subprocess

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--compiler", help="glslangValidator/glslang or glslc executable")
parser.add_argument("--project", type=Path, default=root / "projects/gpu-powder-lab")
args = parser.parse_args()
compiler = args.compiler or shutil.which("glslangValidator") or shutil.which("glslang") or shutil.which("glslc")
if not compiler:
    parser.error("Provide --compiler or add glslangValidator/glslc to PATH")
source = root / "engine/shaders/glsl/powder"
destination = args.project.resolve() / "assets/shaders"
destination.mkdir(parents=True, exist_ok=True)
for name in ("edit", "move", "color", "liquid", "field"):
    output = destination / (name + ".comp.spv")
    flags = ["--target-env=vulkan1.0"] if Path(compiler).stem == "glslc" else ["-V", "--target-env", "vulkan1.0"]
    subprocess.run([compiler, *flags, "-I" + str(source), str(source / (name + ".comp")), "-o", str(output)], check=True)
    validator = shutil.which("spirv-val")
    if validator:
        subprocess.run([validator, "--target-env", "vulkan1.0", str(output)], check=True)
    print(output)

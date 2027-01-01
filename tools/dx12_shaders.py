"""Build D3D12 Shader Model 6.0 modules from OMG's validated shader manifest."""
from hashlib import sha256
import json
from pathlib import Path
from shutil import copyfile
import re
import subprocess
import sys
from tempfile import TemporaryDirectory


def translate(cross, source, module):
    args = [cross, source, "--hlsl", "--shader-model", "60", "--hlsl-auto-binding", "push"]
    if source.name.endswith(".vert.spv"):
        # The shared projection targets a top-left origin with a positive Vulkan
        # viewport. Both APIs use [0, w] depth. Only clip Y needs conversion.
        args.append("--flip-vert-y")
        if module["Input"]:
            # Unlike gl_InstanceIndex, SV_InstanceID excludes the base instance.
            # Instance zero is reserved for draws without an instance transform.
            args.extend(["--hlsl-support-nonzero-basevertex-baseinstance",
                         "--hlsl-basevertex-baseinstance-binding", "2", "0"])
    hlsl = subprocess.check_output(args, text=True)
    if module["push"]:
        # DXC would otherwise allocate b0 when Scene is unused, e.g. for overlay.
        hlsl, count = re.subn(r"(?m)^cbuffer Draw\s*\{", "cbuffer Draw : register(b1)\n{", hlsl)
        if count != 1:
            raise ValueError(f"{source.name}: expected one unbound Draw constant buffer")
    return hlsl


def build(directory, cross, dxc):
    out = Path(directory)
    manifest = json.loads((out / "manifest.json").read_text())
    cache = out.parent / "shader-cache"
    # Include converter and compiler identities: a toolchain change invalidates
    # bytecode even if the SPIR-V and translation options did not change.
    toolchain = sha256(Path(__file__).read_bytes())
    for tool in (cross, dxc):
        toolchain.update(Path(tool).read_bytes())
    with TemporaryDirectory(dir=out) as stage:
        for name, module in manifest["modules"].items():
            source = out / (name + ".spv")
            if sha256(source.read_bytes()).hexdigest() != module["sha256"]:
                raise ValueError(f"{source.name}: shader does not match manifest")
            digest = toolchain.copy()
            digest.update(name.encode())
            digest.update(module["sha256"].encode())
            key = digest.hexdigest()
            outputs = [name + ".dxil"]
            if name == "mesh_cutout.frag":
                outputs.append("strand.frag.dxil")
            if all((cache / (key + file)).exists() for file in outputs):
                for file in outputs:
                    copyfile(cache / (key + file), Path(stage) / file)
                continue
            hlsl = translate(cross, source, module)
            path = Path(stage) / (name + ".hlsl")
            path.write_text(hlsl)
            profile = "vs_6_0" if name.endswith(".vert") else "ps_6_0"
            args = [dxc, "-T", profile, "-E", "main", path]
            subprocess.run([*args, "-Fo", path.with_suffix(".dxil")], check=True)
            if name == "mesh_cutout.frag":
                # D3D12 uses separate bytecode for Vulkan specialization constants.
                if "SPIRV_CROSS_CONSTANT_ID_0" not in hlsl:
                    raise ValueError("Missing strand fringe specialization constant")
                subprocess.run([*args, "-DSPIRV_CROSS_CONSTANT_ID_0=1",
                                "-Fo", Path(stage) / "strand.frag.dxil"], check=True)
            for file in outputs:
                pending = Path(stage) / "cache.tmp"
                copyfile(Path(stage) / file, pending)
                pending.replace(cache / (key + file))

        for path in Path(stage).glob("*.dxil"):
            path.replace(out / path.name)


if __name__ == "__main__":
    build(*sys.argv[1:])

"""Compile validated OMG shader variants and publish their ABI manifest."""
from collections import defaultdict
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

# Input and output vector dimensions in location order, bindings, push block.
VARYINGS = [3, 3, 3, 4, 2, 4, 2, 4, 4, 4]
CONTRACT = {
    "triangle.vert": ([], [3], [], False),
    "triangle.frag": ([3], [4], [], False),
    "shadow.vert": ({0: 3, 3: 2, 6: 4, 7: 4, 8: 4, 9: 4}, [3], [0], True),
    "shadow_cutout.vert": ({0: 3, 3: 2, 4: 2, 6: 4, 7: 4, 8: 4, 9: 4}, [3, 3], [0], True),
    "shadow_cutout.frag": ([3, 3], [], [0, 1], True),
    "mesh_cutout.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "coverage.frag": ([3], [], [0], True),
    "transition.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "mesh.vert": ([3, 3, 3, 2, 2, 4, 4, 4, 4, 4], VARYINGS, [0], True),
    "mesh.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "pbr.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "pbr_mask.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "home.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "home_transition.frag": (VARYINGS, [4, 4, 4], [0, 1, 2, 3, 7], True),
    "overlay.vert": ([], [], [], True),
    "overlay.frag": ([], [4], [5], True),
    "tone.vert": ([], [], [], False),
    "tone.frag": ([], [4], [0, 1, 4, 11, 12, 14], True),
    "planet_tone.frag": ([], [4], [0, 1, 4, 6, 8, 10, 11, 12, 14], True),
    "walk_tone.frag": ([], [4], [0, 1, 4, 6, 8, 10, 11, 12, 14], True),
    "occlusion.frag": ([], [4], [0, 6], False),
    "exposure.frag": ([], [4], [0, 4, 10], True),
    "transport.frag": ([], [4], [0, 2, 4, 6, 10, 11, 12, 13, 14, 15], True),
    "bloom.frag": ([], [4], [0, 10, 11], True),
}


SKINNED = {"mesh_skin.vert": "material/mesh.vert",
           "shadow_skin.vert": "shadow/shadow.vert",
           "shadow_cutout_skin.vert": "shadow/shadow.vert"}
for variant in SKINNED:
    inputs, outputs, bindings, push = CONTRACT[variant.replace("_skin", "")]
    attributes = dict(inputs) if isinstance(inputs, dict) else dict(enumerate(inputs))
    CONTRACT[variant] = (attributes | {10: "uvec4", 11: 4}, outputs, [*bindings, 9], push)


def reflect(name, assembly):
    """Read only the subset of SPIR-V types supported by our pipeline layout."""
    decorations = defaultdict(dict)
    members = defaultdict(dict)
    ops = {}
    for line in assembly.splitlines():
        tokens = line.split()
        if tokens[:1] == ["OpDecorate"]:
            decorations[tokens[1]][tokens[2]] = tokens[3:]
        elif tokens[:1] == ["OpMemberDecorate"]:
            members[tokens[1], int(tokens[2])][tokens[3]] = tokens[4:]
        elif tokens[1:2] == ["="]:
            ops[tokens[0]] = tokens[2:]

    def require(condition, message):
        if not condition:
            raise ValueError(f"{name} ABI mismatch: {message}")

    if name.endswith(".frag"):
        cutout = "OpTerminateInvocation" in assembly or "OpKill" in assembly
        masked = {"transition.frag", "home_transition.frag", "coverage.frag",
                  "mesh_cutout.frag", "shadow_cutout.frag", "pbr_mask.frag"}
        require(cutout == (name in masked), "unexpected coverage path")

    def vector(t):
        op = ops[t]
        require(op[0] == "OpTypeVector" and ops[op[1]] == ["OpTypeFloat", "32"], f"float vector {t}")
        return int(op[2])

    def fixed_array(t, length, stride):
        a = ops[t]
        require(a[0] == "OpTypeArray" and ops[a[2]][-1] == str(length)
                and decorations[t].get("ArrayStride") == [str(stride)],
                f"{length} elements, stride {stride}")
        return a[1]

    def block(t, offsets, matrices=0, scene=False, packed=False, volume=False):
        op = ops[t]
        require(op[0] == "OpTypeStruct" and len(op) == len(offsets) + 1, f"block {t}")
        for i, (member, offset) in enumerate(zip(op[1:], offsets)):
            layout = members[t, i]
            require(layout.get("Offset") == [str(offset)], f"field {i}, expected offset {offset}")
            if i < matrices or (scene and i in (26, 27)):
                matrix = ops[member]
                require(matrix[0] == "OpTypeMatrix" and matrix[2] == "4" and vector(matrix[1]) == 4
                        and "ColMajor" in layout and layout.get("MatrixStride") == ["16"], "column mat4")
            elif packed and i == len(offsets) - 1:
                v = ops[member]
                require(v[0] == "OpTypeVector" and v[2] == "4" and
                        ops[v[1]] == ["OpTypeInt", "32", "0"], "packed environment samples")
            elif scene and i == 17:
                block(fixed_array(member, 16, 64), [0, 16, 32, 48])
            elif scene and i == 18:
                block(fixed_array(member, 16, 208), [0, 16, 112, 144, 160, 176, 192], volume=True)
            elif volume and i in (1, 2):
                item = fixed_array(member, 6 if i == 1 else 2, 16)
                require(vector(item) == 4, "rectangle and height vectors")
            else:
                require(vector(member) == 4, f"vec4 field {i}")

    io = {"Input": {}, "Output": {}}
    bindings = []
    push = False
    for ident, op in ops.items():
        if op[0] != "OpVariable" or op[2] in ("Function", "Private"):
            continue
        storage = op[2]
        t = ops[op[1]][2]
        attrs = decorations[ident]
        if storage in io:
            if "Location" in attrs:
                location = int(attrs["Location"][0])
                if name in SKINNED and storage == "Input" and location == 10:
                    v = ops[t]
                    require(v[0] == "OpTypeVector" and v[2] == "4" and
                            ops[v[1]] == ["OpTypeInt", "32", "0"], "unsigned joint indices")
                    io[storage][location] = "uvec4"
                else:
                    io[storage][location] = vector(t)
        elif storage == "PushConstant":
            block(t, [0, 64, 80, 96, 112], matrices=1, packed=True)
            push = True
        else:
            require(attrs.get("DescriptorSet") == ["0"] and "Binding" in attrs, f"set 0 for {ident}")
            binding = int(attrs["Binding"][0])
            bindings.append(binding)
            if binding == 0:
                require(storage == "Uniform", "scene uniform")
                block(t, [0, 64, 128, 144, 160, 176, 192, 208, 224, 240, 256, 272, 288, 304, 320, 336, 352, 368, 1392, 4720, 4736, 4752, 4768, 4784, 4800, 4816, 4832, 4896],
                      matrices=2, scene=True)
            elif binding == 9:
                layout = members[t, 0]
                require(storage == "StorageBuffer" and ops[t][0] == "OpTypeStruct" and
                        len(ops[t]) == 2 and layout.get("Offset") == ["0"] and "NonWritable" in layout
                        and "ColMajor" in layout and layout.get("MatrixStride") == ["16"], "skin palette")
                array = ops[t][1]
                require(ops[array][0] == "OpTypeRuntimeArray" and
                        decorations[array].get("ArrayStride") == ["64"], "joint stride")
                matrix = ops[ops[array][1]]
                require(matrix[0] == "OpTypeMatrix" and matrix[2] == "4" and
                        vector(matrix[1]) == 4, "joint mat4")
            elif binding == 5:
                block_type = ops[t]
                require(storage == "StorageBuffer" and block_type[0] == "OpTypeStruct" and
                        len(block_type) == 2 and members[t, 0].get("Offset") == ["0"] and
                        "NonWritable" in members[t, 0], "read-only overlay block")
                pixels = ops[block_type[1]]
                require(pixels[0] == "OpTypeRuntimeArray" and
                        decorations[block_type[1]].get("ArrayStride") == ["4"] and
                        ops[pixels[1]] == ["OpTypeInt", "32", "0"], "RGBA8 overlay")
            else:
                require(storage == "UniformConstant" and ops[t][0] == "OpTypeSampledImage", "sampler")
                image = ops[ops[t][1]]
                require(image[2:] == ["2D", "0", "0", "0", "1", "Unknown"]
                        and ops[image[1]] == ["OpTypeFloat", "32"], "sampler2D")
    inputs, outputs, expected, has_push = CONTRACT[name]
    require(io == {"Input": inputs if isinstance(inputs, dict) else dict(enumerate(inputs)), "Output": dict(enumerate(outputs))}, f"I/O {io}")
    require(sorted(bindings) == expected and push == has_push, f"bindings {bindings}, push={push}")
    return {**io, "bindings": sorted(bindings), "push": push}


ABI = 26
TARGET = "--target-env=vulkan1.3"
WORLD = {"mesh.frag", "mesh_cutout.frag", "transition.frag", "home.frag",
         "home_transition.frag", "walk_tone.frag"}
VARIANTS = {
    "planet_tone.frag": ("postprocess/tone.frag", "OMG_PLANET"),
    "transition.frag": ("material/mesh.frag", "OMG_TRANSITION"),
    "home_transition.frag": ("material/home.frag", "OMG_TRANSITION"),
    "mesh_cutout.frag": ("material/mesh.frag", "OMG_ALPHA_CUTOUT"),
    "pbr_mask.frag": ("material/pbr.frag", "OMG_ALPHA_CUTOUT"),
    "shadow_cutout.vert": ("shadow/shadow.vert", "OMG_ALPHA_CUTOUT"),
    **{name: (source, "OMG_SKIN") for name, source in SKINNED.items()},
}


def modules(profile):
    if profile not in ("core", "world"):
        raise ValueError("unknown shader profile")
    return sorted(CONTRACT.keys() - (WORLD if profile == "core" else set()))


def compile_module(directory, compiler, validator, disassembler, profile, radius, name):
    """One command per variant. glslc resolves includes with this variant's defines."""
    out = Path(directory)
    out.mkdir(exist_ok=True, parents=True)
    if name in VARIANTS:
        source, define = VARIANTS[name]
        defines = [define]
    else:
        # A generated module name must identify exactly one source.
        source_path, = Path(".").glob("*/" + name)
        source = source_path.as_posix()
        defines = []
    if name == "shadow_cutout_skin.vert":
        defines.append("OMG_ALPHA_CUTOUT")
    if source in ("material/pbr.frag", "material/mesh.frag", "material/home.frag"):
        defines.append("PCF_RADIUS=" + radius)
    if profile == "core":
        defines.append("SW_CORE_ONLY")
    flags = [TARGET, "-I.", *("-D" + d for d in defines)]
    version = subprocess.check_output([compiler, "--version"], text=True).strip()
    expanded = subprocess.check_output([compiler, *flags, "-E", source])
    key = sha256(json.dumps([ABI, version, source, flags]).encode() + expanded).hexdigest()
    cached = out.parent / (key + ".spv")
    target = out / (name + ".spv")
    # Some glslc versions send -M output to stdout even with -MF. Resolve
    # project-relative inputs here, before CMake interprets the depfile
    # relative to the build tree. Checkout prefixes may contain spaces.
    deps = subprocess.check_output([compiler, *flags, "-M", "-MT", "module", source], text=True)
    label, separator, files = deps.partition(":")
    if label != "module" or not separator or not files.strip():
        raise ValueError(f"{source}: missing shader dependency rule")
    def escaped(path):
        return path.resolve().as_posix().replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$")
    inputs = (escaped(Path(f)) for f in files.replace("\\\n", " ").split())
    (out / (name + ".d")).write_text(f"{escaped(target)}: {' '.join(inputs)}\n", encoding="utf8")
    with TemporaryDirectory(dir=out) as temp:
        staged = Path(temp) / target.name
        if cached.exists():
            staged.write_bytes(cached.read_bytes())
        else:
            stage = "-fshader-stage=" + Path(source).suffix[1:]
            subprocess.run([compiler, TARGET, stage, "-", "-o", staged], input=expanded, check=True)
        subprocess.run([validator, "--target-env", "vulkan1.3", staged], check=True)
        assembly = subprocess.check_output([disassembler, "--raw-id", staged], text=True)
        data = staged.read_bytes()
        metadata = dict(reflect(name, assembly), key=key, flags=flags, source=source,
                        compiler=version, sha256=sha256(data).hexdigest())
        if not cached.exists():
            pending = Path(temp) / "cache.tmp"
            pending.write_bytes(data)
            pending.replace(cached)
        staged.replace(target)
        (out / (name + ".json")).write_text(json.dumps(metadata))


def publish(directory, output, profile):
    """Publish one complete, validated generation. Runtime watches the manifest."""
    stage, out = Path(directory), Path(output)
    out.mkdir(exist_ok=True, parents=True)
    manifest = {"abi": ABI, "target": TARGET, "profile": profile, "modules": {}}
    with TemporaryDirectory(dir=out) as temp:
        for name in modules(profile):
            info = json.loads((stage / (name + ".json")).read_text())
            version = info.pop("compiler")
            if version != manifest.setdefault("compiler", version):
                raise ValueError("inconsistent shader compiler versions")
            file = name + ".spv"
            data = (stage / file).read_bytes()
            if sha256(data).hexdigest() != info["sha256"]:
                raise ValueError(f"{name}: staged SPIR-V does not match reflection")
            manifest["modules"][name] = info
            (Path(temp) / file).write_bytes(data)
        for path in Path(temp).iterdir():
            path.replace(out / path.name)
        marker = Path(temp) / "manifest.json"
        marker.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        marker.replace(out / marker.name)
    if profile == "core":
        for name in WORLD:
            for suffix in (".spv", ".dxil"):
                (out / (name + suffix)).unlink(missing_ok=True)
        (out / "strand.frag.dxil").unlink(missing_ok=True)


if __name__ == "__main__":
    action, *args = sys.argv[1:]
    if action == "list":
        print(";".join(modules(*args)))
    elif action == "compile":
        compile_module(*args)
    elif action == "publish":
        publish(*args)
    else:
        raise ValueError("unknown shader build action")

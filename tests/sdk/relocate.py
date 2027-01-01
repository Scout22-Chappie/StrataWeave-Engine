"""Build a source consumer, move the SDK away from its inputs and consume it again."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
# Request Importers without Animation in find_package: it must bring its dependency.
PROFILES = {
    'foundation': (), 'physics': ('Physics',), 'animation': ('Animation',),
    'importers': ('Importers',), 'graphics': ('Graphics',), 'ui': ('UI',),
    'diffusion': ('Diffusion',), 'headless': ('Physics', 'Importers'),
    'full': ('Physics', 'Importers', 'Graphics', 'UI', 'Diffusion'),
    'animation-generic': ('Animation',), 'physics-core': ('Physics',),
}


def stage_source(profile, source):
    engine = source / 'engine'
    if profile not in ('foundation', 'physics', 'physics-core'):
        # Exercise the repository entry point, with no .git, tests, game or assets.
        shutil.copy2(ROOT / 'CMakeLists.txt', source / 'CMakeLists.txt')
        shutil.copytree(ROOT / 'engine', source / 'engine')
        if 'Importers' in PROFILES[profile] or 'Graphics' in PROFILES[profile]:
            shutil.copytree(ROOT / 'tools', source / 'tools')
        if 'Importers' in PROFILES[profile]:
            shutil.copytree(ROOT / 'schemas', source / 'schemas')
            shutil.copy2(ROOT / 'strataweave.capabilities.json', source)
        if profile in ('headless', 'full'):
            shutil.copy2(ROOT / 'AGENT_API.md', source)
        if 'Graphics' in PROFILES[profile]:
            shutil.copytree(ROOT / 'shaders', source / 'shaders')
        return source

    # Also test add_subdirectory(engine) on a physically reduced SDK archive.
    engine.mkdir()
    parts = ['core', 'ecs', 'input', 'logging', 'memory', 'scene', 'threading', 'geometry', 'persistence']
    files = ['CMakeLists.txt', 'foundation.cmake', 'resources/resource_manager.hpp', 'resources/paths.hpp',
             'world/coordinates.hpp', 'world/schedule.hpp', 'cmake/Options.cmake', 'cmake/Compiler.cmake',
             'cmake/Export.cmake', 'cmake/StrataWeaveConfig.cmake.in']
    if profile != 'foundation':
        parts.append('physics')
        files.append('cmake/Physics.cmake')
    for part in parts:
        shutil.copytree(ROOT / 'engine' / part, engine / part, ignore=shutil.ignore_patterns('interior_motion.*'))
    for file in files:
        (engine / file).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / 'engine' / file, engine / file)
    return engine


def verify(directory, components, compile_only_gpu):
    expected = {'SDK.foundation', *('SDK.' + c.lower() for c in components if c != 'Importers')}
    if 'Importers' in components:
        expected.update({'SDK.animation', 'SDK.importers', 'SDK.scene_asset', 'SDK.contract', 'SDK.preview'})
    ctest = ['ctest', '--test-dir', directory]
    listing = json.loads(subprocess.check_output([*ctest, '--show-only=json-v1']))
    actual = {test['name'] for test in listing['tests']}
    if actual != expected:
        raise RuntimeError(f'{actual} != {expected}')
    ctest.extend(['--output-on-failure', '--no-tests=error'])
    subprocess.run([*ctest, '-LE', 'gpu'], check=True)
    if 'Graphics' in components:
        if compile_only_gpu:
            print('SDK.graphics: compiled and linked; GPU runtime: not_verified', flush=True)
        else:
            subprocess.run([*ctest, '-L', 'gpu', '--verbose'], check=True)


def check(profile, args, cmake_options):
    case = args.output / profile
    source, build = case / 'src', case / 'source-check'
    original, moved = case / 'A', case / 'moved SDK'
    consumer, installed = args.output / 'consumer', case / 'installed-check'
    source.mkdir(parents=True)
    entry = stage_source(profile, source)
    print(f'=== {profile} {args.config} ===', flush=True)
    components = PROFILES[profile]
    common = ['-G', 'Ninja', f'-DCMAKE_BUILD_TYPE={args.config}', '-DCMAKE_INSTALL_LIBDIR=lib',
              '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
              '-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF', '-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF',
              '-DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON', *cmake_options]
    options = [f'-DSW_SOURCE={entry.as_posix()}']
    for component in components:
        options.append('-DSW_ENABLE_DIFFUSION=ON' if component == 'Diffusion' else f'-DSW_BUILD_{component.upper()}=ON')
    if 'Graphics' in components:
        options.append(f'-DOMG_RHI={args.backend}')
        if profile == 'graphics':
            options.append('-DSW_GRAPHICS_WORLD_EFFECTS=OFF')
    else:
        common.extend(['-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON', '-DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON',
                       '-DCMAKE_DISABLE_FIND_PACKAGE_Python3=ON'])
    if 'Importers' in components:
        options.extend(['-DSW_BUILD_ANIMATION=ON', f'-DSW_WITH_JPEG={"ON" if args.jpeg else "OFF"}'])
    else:
        common.extend(['-DCMAKE_DISABLE_FIND_PACKAGE_json-c=ON', '-DCMAKE_DISABLE_FIND_PACKAGE_JPEG=ON'])
        if not ('Graphics' in components and args.backend == 'DX12'):
            common.append('-DCMAKE_DISABLE_FIND_PACKAGE_PNG=ON')
    agent = profile in ('headless', 'full')
    if agent:
        options.append('-DSW_BUILD_AGENT=ON')
    if profile == 'animation-generic':
        options.append('-DSW_BUILD_HUMANOID=OFF')
    if profile == 'physics-core':
        options.extend(['-DSW_BUILD_PHYSICS_STREAMING=OFF', '-DSW_BUILD_CHARACTER_CONTROLLER=OFF',
                        '-DSW_BUILD_VEHICLE_PHYSICS=OFF', '-DSW_BUILD_VEHICLE_GAMEPLAY=OFF'])

    def consume(directory, *flags):
        subprocess.run(['cmake', '-S', consumer, '-B', directory, *common, *flags], check=True)
        subprocess.run(['cmake', '--build', directory], check=True)
        verify(directory, components, args.compile_only_gpu)
        return (directory / 'checked_headers.txt').read_text(encoding='utf-8')

    source_headers = consume(build, *options)
    agent_exe = 'sw-agent.exe' if os.name == 'nt' else 'sw-agent'
    if agent:
        executable, = build.rglob(agent_exe)
        subprocess.run([sys.executable, ROOT / 'tests/agent.py', executable], cwd=case, check=True)
    subprocess.run(['cmake', '--install', build, '--prefix', original], check=True)
    original.rename(moved)
    source.rename(case / 'original-inputs')
    build.rename(case / 'original-build')
    installed_headers = consume(installed, f'-DStrataWeave_DIR={moved.as_posix()}/lib/cmake/StrataWeave',
                                '-DSW_COMPONENTS=' + ';'.join(components))
    if installed_headers != source_headers:
        raise RuntimeError('source and relocated SDK public header manifests differ')
    commands = subprocess.check_output(['ninja', '-C', installed, '-t', 'commands'], text=True).replace('\\', '/')
    if moved.as_posix() not in commands or any(path.as_posix() + '/' in commands
                                               for path in (original, build, source, ROOT / 'engine')):
        raise RuntimeError('consumer did not exclusively use the relocated SDK')
    if agent:
        subprocess.run([sys.executable, ROOT / 'tests/agent.py', moved / 'bin' / agent_exe], cwd=case, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new directory for disposable sources and both consumers')
    parser.add_argument('--config', choices=('Debug', 'Release'), default='Release')
    parser.add_argument('--profiles', nargs='+', choices=PROFILES, default=['foundation', 'physics'])
    parser.add_argument('--backend', choices=('Vulkan', 'DX12'), default='Vulkan')
    parser.add_argument('--compile-only-gpu', action='store_true', help='no device: report GPU runtime not_verified')
    parser.add_argument('--jpeg', action='store_true', help='enable JPEG for Importers profiles')
    args, cmake_options = parser.parse_known_args()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    shutil.copytree(ROOT / 'tests/sdk', args.output / 'consumer')
    for profile in args.profiles:
        check(profile, args, cmake_options)


if __name__ == '__main__':
    main()

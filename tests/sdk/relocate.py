"""Run from a configured toolchain: python tests/sdk/relocate.py OUTPUT [cmake options]."""
from pathlib import Path
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
base = Path(sys.argv[1]).resolve()
base.mkdir(parents=True, exist_ok=False)
consumer = base / 'consumer'
shutil.copytree(root / 'tests/sdk', consumer)
common = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
          '-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF', '-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF',
          '-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON', '-DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON',
          '-DCMAKE_DISABLE_FIND_PACKAGE_PNG=ON', '-DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON',
          '-DCMAKE_DISABLE_FIND_PACKAGE_Python3=ON', *sys.argv[2:]]


def call(*args):
    subprocess.run(args, cwd=base, check=True)


def build(src, directory, *args):
    call('cmake', '-S', src, '-B', directory, *common, *args)
    call('cmake', '--build', directory)


def verify(directory, names):
    result = subprocess.check_output(['ctest', '--test-dir', directory, '-N'], text=True)
    actual = {line.split(': ')[1].strip() for line in result.splitlines() if 'Test #' in line}
    if actual != names:
        raise RuntimeError(f'{actual} != {names}')
    call('ctest', '--test-dir', directory, '--output-on-failure', '--no-tests=error')


for physics in (False, True):
    case = base / ('physics' if physics else 'foundation')
    engine = case / 'src/engine'
    engine.mkdir(parents=True)
    for part in ('core', 'ecs', 'input', 'logging', 'memory', 'scene', 'threading', 'geometry', 'persistence'):
        shutil.copytree(root / 'engine' / part, engine / part)
    files = ['CMakeLists.txt', 'foundation.cmake', 'resources/resource_manager.hpp', 'resources/paths.hpp',
             'world/coordinates.hpp', 'world/schedule.hpp', 'cmake/Options.cmake', 'cmake/Compiler.cmake',
             'cmake/Export.cmake', 'cmake/StrataWeaveConfig.cmake.in']
    names = {'SDK.foundation'}
    if physics:
        names.add('SDK.physics')
        files.append('cmake/Physics.cmake')
        shutil.copytree(root / 'engine/physics', engine / 'physics', ignore=shutil.ignore_patterns('interior_motion.*'))
    for file in files:
        (engine / file).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / 'engine' / file, engine / file)
    build(consumer, case / 'source-check', f'-DSW_SOURCE={engine.as_posix()}', f'-DSW_BUILD_PHYSICS={int(physics)}')
    verify(case / 'source-check', names)
    call('cmake', '--install', case / 'source-check', '--prefix', case / 'A')
    shutil.copytree(case / 'A', case / 'B')
    (case / 'A').rename(case / 'original-install')
    (case / 'src').rename(case / 'original-inputs')
    build(consumer, case / 'C', f'-DStrataWeave_DIR={case.as_posix()}/B/lib/cmake/StrataWeave',
          '-DSW_COMPONENTS=' + ('Physics' if physics else 'Foundation'))
    verify(case / 'C', names)
    commands = subprocess.check_output(['ninja', '-C', case / 'C', '-t', 'commands'], text=True).replace('\\', '/')
    if (case / 'B').as_posix() not in commands or any(path.as_posix() + '/' in commands for path in
            (case / 'A', case / 'source-check', case / 'src', root / 'engine')):
        raise RuntimeError('consumer did not exclusively use the relocated SDK')

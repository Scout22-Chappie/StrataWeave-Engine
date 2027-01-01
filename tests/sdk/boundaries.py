"""Check engine inputs, including relative paths and consumer target injection."""
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory

INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"\n]+)', re.MULTILINE)
COMMAND = re.compile(r'\b(include|add_subdirectory|add_library|add_executable|target_\w+|add_dependencies|set_property)\s*\(([^)]*)\)', re.I)
HOST = re.compile(r'(?<![\w])(?:omg_(?:runtime|server|home|world_save|character|survey_render|planet_link)|lm_\w+|LivingMeridian::\w+)(?!\w)')
UPPER = {'game', 'games', 'server', 'frontend'}


def violations(root):
    def upper(file, raw):
        raw = raw.replace('\\', '/')
        if raw.split('/')[0] in UPPER:
            return True
        for key in ('SW_ROOT', 'CMAKE_SOURCE_DIR', 'PROJECT_SOURCE_DIR'):
            raw = raw.replace('${' + key + '}', str(root))
        raw = raw.replace('${CMAKE_CURRENT_SOURCE_DIR}', str(file.parent))
        resolved = (file.parent / raw).resolve()
        return any(resolved.is_relative_to(root / part) for part in UPPER)

    for file in (root / 'engine').rglob('*'):
        if file.suffix in {'.hpp', '.cpp', '.h', '.c', '.inl'}:
            for match in INCLUDE.finditer(file.read_text(encoding='utf-8')):
                if upper(file, match[1]):
                    yield file, match[0]
        elif file.name == 'CMakeLists.txt' or file.suffix == '.cmake':
            cmake = re.sub(r'#[^\n]*', '', file.read_text(encoding='utf-8'))
            for command in COMMAND.finditer(cmake):
                if HOST.search(command[2]) or any(upper(file, arg.strip('"')) for arg in command[2].split() if '/' in arg):
                    yield file, command[0]


def main(root):
    with TemporaryDirectory() as tmp:
        engine = Path(tmp).resolve() / 'engine'
        engine.mkdir()
        (engine / 'source.cpp').write_text('#include "../game/entry.hpp"\n#include <game/profile.hpp>\n')
        (engine / 'CMakeLists.txt').write_text('target_sources(omg_runtime PRIVATE stuff.cpp)\n'
                                               'target_link_libraries(core PRIVATE\n  omg_world_save)\n'
                                               'include(${PROJECT_SOURCE_DIR}/game/host.cmake)\n')
        if len(list(violations(engine.parent))) != 5:
            raise SystemExit('boundary checker failed to reject injected dependencies')
    errors = list(violations(root.resolve()))
    for path, issue in errors:
        print(f'{path}: {issue}')
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main(Path(sys.argv[1])))

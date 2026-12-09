"""Windows Emscripten driver adapter for the pinned SDK."""
import os
import runpy
import sys
from pathlib import Path


def main():
    driver = Path(sys.argv[1]).resolve()
    sys.argv = [str(driver), *sys.argv[2:]]
    sys.path.insert(0, str(driver.parent))
    os.environ.pop('_PYTHON_SYSCONFIGDATA_NAME', None)

    from tools import shared

    original = shared.check_call
    packager = os.path.normcase(os.path.abspath(shared.FILE_PACKAGER))
    script = driver.parent / 'tools' / 'file_packager.py'

    def check_call(command, *args, **kwargs):
        if (isinstance(command, (list, tuple)) and command and
                os.path.normcase(os.path.abspath(command[0])) == packager):
            command = [sys.executable, '-E', '-X', 'utf8', str(script), *command[1:]]
        return original(command, *args, **kwargs)

    shared.check_call = check_call
    runpy.run_path(str(driver), run_name='__main__')


if __name__ == '__main__':
    main()

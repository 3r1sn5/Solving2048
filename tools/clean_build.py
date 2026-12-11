"""Remove explicitly named build binaries, one at a time; never recurse."""
import argparse
from pathlib import Path
import stat

ROOT = Path(__file__).resolve().parents[1]
DATA_DIRS = tuple((ROOT/name).resolve() for name in ('models', 'runs', 'reports', 'experiments'))
BINARY_MAGIC = (b'\x7fELF', b'MZ', b'\xfe\xed\xfa\xce', b'\xce\xfa\xed\xfe',
                b'\xfe\xed\xfa\xcf', b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe')


def build_file(value):
    path = Path(value).absolute()
    # Resolve parent directories without following a final symlink to its target.
    location = path.parent.resolve()/path.name
    if any(location == folder or folder in location.parents for folder in DATA_DIRS):
        raise ValueError(f'refusing to clean a data path: {path}')
    if path.suffix.lower() in {'.w', '.pcn', '.state', '.cfg', '.md', '.cpp', '.h', '.py'}:
        raise ValueError(f'refusing to clean a model, state, source or config: {path}')
    try:
        info = path.lstat()
    except FileNotFoundError:
        return path
    if stat.S_ISLNK(info.st_mode):
        return path  # unlink only the link, never the target
    if not stat.S_ISREG(info.st_mode):
        raise ValueError(f'refusing to clean a directory or special file: {path}')
    with path.open('rb') as file:
        magic = file.read(4)
    if not magic.startswith(BINARY_MAGIC):
        raise ValueError(f'refusing to clean a non-binary file: {path}')
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('outputs', nargs='+')
    args = parser.parse_args()
    try:
        # Validate every path before deleting anything.
        paths = [build_file(value) for value in args.outputs]
    except (ValueError, OSError) as error:
        parser.exit(1, f'{error}\n')
    for path in dict.fromkeys(paths):
        try:
            path.unlink()
        except FileNotFoundError:
            continue
        print(f'Removed {path}')


if __name__ == '__main__':
    main()

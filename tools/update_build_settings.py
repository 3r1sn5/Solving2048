"""Update a build-settings dependency only when compiler settings change."""
import argparse
import json
from pathlib import Path
import os
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    for key in ('compiler', 'compiler-version', 'std', 'tree-std', 'optimization',
                'flags', 'architecture', 'instructions'):
        parser.add_argument('--'+key, required=True)
    args = vars(parser.parse_args())
    path = args.pop('output')
    contents = json.dumps(args, sort_keys=True, indent=2)+'\n'
    if path.is_file() and path.read_text() == contents:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    descriptor, name = tempfile.mkstemp(prefix=path.name+'.', suffix='.pending', dir=path.parent)
    pending = Path(name)
    try:
        with os.fdopen(descriptor, 'w') as output:
            output.write(contents)
        pending.replace(path)
    finally:
        pending.unlink(missing_ok=True)


if __name__ == '__main__':
    main()

"""Run compiled PCN core tests with a private temporary checkpoint."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--network', required=True, type=Path)
    parser.add_argument('--log-update', required=True, type=Path)
    parser.add_argument('--physics', required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='pcn-core-tests-') as work:
        subprocess.run([str(args.network.resolve()), str(Path(work)/'checkpoint.pcn')], check=True)
    subprocess.run([str(args.log_update.resolve())], check=True)
    subprocess.run([str(args.physics.resolve())], check=True)


if __name__ == '__main__':
    main()

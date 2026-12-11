"""Small end-to-end checks for the official solver; files stay in /tmp."""
import argparse
from pathlib import Path
import re
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--solver', required=True, type=Path)
    parser.add_argument('--base-model', required=True, type=Path)
    args = parser.parse_args()
    binary = args.solver.resolve()
    root = Path(__file__).resolve().parents[1]
    work = Path(tempfile.mkdtemp(prefix='solver-pcn-cli-'))
    models = {}
    for patterns, goal in ((4, 2048), (8, 1001024512)):
        path = work / f'pcn{patterns}.pcn'
        path.write_bytes(struct.pack('<8sIIfI', b'PCLN0001', goal, patterns * (1 << 24), 32., 0))
        models[patterns] = path

    def field(sgf, key):
        match = re.search(r'(?:^|\n)' + re.escape(key) + r'\s*[:=]\s*([^\n\]]*)', sgf)
        if not match:
            raise AssertionError(f'missing SGF field {key}')
        return match.group(1).strip()

    def config(folder, mode, patterns=4, percentage=10, overrides=None):
        values = {}
        for line in (root/'solver/solver.cfg.example').read_text().splitlines():
            line = line.split('#', 1)[0].strip()
            if line:
                key, value = line.split('=', 1)
                values[key] = value
        values.update(winning_tile='32', node_limit='1000', progress_interval='0',
                      use_transposition_table='true', use_tt_symmetry='true',
                      load_tt='false', save_tt='true', tt_path=str(folder/'proof.tt'),
                      use_rzone='true', use_rzone_symmetry='true',
                      rzone_active_pruning='true', load_rz='false', save_rz='true',
                      rz_path=str(folder/'proof.rz'), opening='16@0,16@1',
                      sgf_path=str(folder/'proof.sgf'), pcn_mode=mode,
                      pcn_path=str(models[patterns]), pcn_q_band=str(percentage))
        if mode == 'main':
            values.pop('network', None)
            values.pop('model_path', None)
        else:
            values.update(network='4x6patt', model_path=str(args.base_model.resolve()))
        values.update(overrides or {})
        path = folder/'solver.cfg'
        path.write_text(''.join(f'{key}={value}\n' for key, value in values.items()))
        return path

    def run(name, mode, patterns=4, percentage=10, overrides=None, batch=False, ok=True):
        folder = work/name
        folder.mkdir()
        path = config(folder, mode, patterns, percentage, overrides)
        command = [str(binary), '--config', str(path)]
        if batch:
            openings = folder/'openings.txt'
            openings.write_text('16@0,16@1\n16@0,16@4\n')
            command += ['--openings-file', str(openings), '--output-dir', str(folder/'batch'), '--verify']
        result = subprocess.run(command, cwd=root, capture_output=True, text=True)
        (folder/'run.log').write_text(result.stdout+result.stderr)
        if (result.returncode == 0) != ok:
            raise AssertionError((name, result.returncode, result.stdout, result.stderr))
        if not ok:
            assert not (folder/'proof.sgf').exists()
            return
        if batch:
            assert result.stdout.count('loaded PCN:') == 1, 'PCN reloaded per opening'
            assert 'batch proof status: VERIFIED' in result.stdout
            files = sorted((folder/'batch/sgf').glob('*.sgf'))
            assert len(files) == 2
        else:
            assert 'root result: WIN' in result.stdout
            files = [folder/'proof.sgf']
        for file in files:
            sgf = file.read_text()
            if mode == 'off':
                assert 'pcn_mode = ' not in sgf
                continue
            assert field(sgf, 'pcn_mode') == mode
            assert field(sgf, 'pcn_architecture') == f'{patterns}x6'
            assert int(field(sgf, 'pcn_training_goal_id')) == (2048 if patterns == 4 else 1001024512)
            assert abs(float(field(sgf, 'pcn_q_band_percent')) - percentage) < 1e-12
            assert abs(float(field(sgf, 'pcn_q_band_fraction')) - percentage/100) < 1e-12
            if mode == 'main':
                assert field(sgf, 'base_model_loaded') == '0'
                assert field(sgf, 'base_value_evaluations') == '0'
            else:
                assert field(sgf, 'base_model_loaded') == '1'
        if mode == 'main' and not batch:
            assert int(field(files[0].read_text(), 'cost_evaluations')) > 0
        print('PASS', name, flush=True)

    run('baseline', 'off', overrides={'pcn_path': str(work/'ignored-missing')})
    for patterns in (4, 8):
        run(f'main{patterns}', 'main', patterns)
        run(f'support{patterns}', 'supporting', patterns)
    run('fractional-percent', 'supporting', 4, .835)
    run('zero-percent', 'supporting', 4, 0)
    run('main-bad-unused-q', 'main', 4, overrides={'network': 'unused', 'model_path': '/missing/q.w'})
    run('main-batch', 'main', 8, batch=True)
    run('support-batch', 'supporting', 4, batch=True)
    run('missing-model', 'main', overrides={'pcn_path': str(work/'missing.pcn')}, ok=False)
    bad = work/'bad.pcn'
    bad.write_bytes(b'not PCN')
    run('bad-model', 'main', overrides={'pcn_path': str(bad)}, ok=False)
    bad.write_bytes(struct.pack('<8sIIfI', b'PCLN0001', 32, 3*(1 << 24), 1., 0))
    run('bad-architecture', 'main', overrides={'pcn_path': str(bad)}, ok=False)
    print('PASS official solver PCN single/batch integration,', work)


if __name__ == '__main__':
    main()

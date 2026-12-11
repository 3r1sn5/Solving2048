"""Short deterministic integration checks; all generated files stay in /tmp."""
import argparse
import hashlib
from pathlib import Path
import struct
import signal
import subprocess
import tempfile
import time


def values(path):
    return dict(line.split('=', 1) for line in path.read_text().splitlines()
                if line and not line.startswith('#'))


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', required=True, type=Path)
    parser.add_argument('--q-model', type=Path)
    args = parser.parse_args()
    binary = args.binary.resolve()
    work = Path(tempfile.mkdtemp(prefix='pcn-training-cli-'))

    def run(*command, ok=True):
        result = subprocess.run([str(binary), *map(str, command)], capture_output=True, text=True)
        if (result.returncode == 0) != ok:
            raise AssertionError((command, result.returncode, result.stdout, result.stderr))
        return result

    common = ['--goal', '32', '--validation-games', '0', '--test-games', '0',
              '--log-interval', '1', '--checkpoint-interval', '0', '--failure-power', '1400']
    run('train', '--output', work/'whole', '--games', 6, *common)
    run('train', '--output', work/'part', '--games', 3, *common)
    run('resume', '--state', work/'part/final.state', '--output', work/'resumed', '--games', 6)
    whole = values(work/'whole/final.state')
    resumed = values(work/'resumed/final.state')
    for key in ('state_games', 'state_wins', 'state_updates', 'seed_offset', 'seed', 'failure_power'):
        assert whole[key] == resumed[key], key
    assert digest(work/'whole/checkpoint-6.pcn') == digest(work/'resumed/checkpoint-6.pcn'), 'resume changed weights'
    raw = (work/'whole/checkpoint-6.pcn').read_bytes()
    magic, goal, size = struct.unpack_from('<8sII', raw)
    assert magic == b'PCLN0001' and goal == 32
    assert size in (4*(1 << 24), 8*(1 << 24))
    assert whole['architecture'] == ('4x6' if size == 4*(1 << 24) else '8x6')

    run('curriculum', '--state', work/'part/final.state', '--goal', 64,
        '--output', work/'stage', '--games', 2)
    stage = values(work/'stage/final.state')
    assert stage['goal'] == '64' and stage['source_goal'] == '32'
    assert stage['seed_offset'] == '3' and stage['state_games'] == '2'
    # Existing .pcn files need no format conversion. Legacy metadata is explicit.
    run('resume', '--input', work/'part/checkpoint-3.pcn', '--source-goal', 32,
        '--seed-offset', 0, '--completed-games', 3, '--wins', values(work/'part/final.state')['state_wins'],
        '--updates', values(work/'part/final.state')['state_updates'], '--output', work/'legacy', '--games', 6, *common)
    assert digest(work/'legacy/checkpoint-6.pcn') == digest(work/'whole/checkpoint-6.pcn'), 'legacy resume differs'
    run('resume', '--state', work/'part/final.state', '--output', work/'bad-alpha', '--games', 6, '--alpha', '.2', ok=False)
    run('resume', '--state', work/'part/final.state', '--output', work/'bad-goal', '--games', 6, '--goal', 64, ok=False)
    run('curriculum', '--input', work/'part/checkpoint-3.pcn', '--source-goal', 64,
        '--seed-offset', 3, '--output', work/'wrong-target', '--goal', 128, '--games', 1, ok=False)
    run('train', '--output', work/'whole', '--games', 1, *common, ok=False)
    run('train', '--print-config', '--goal', 32, '--alpha', 'nan', ok=False)
    # Config/CLI precedence is explicit and parsing does not start a job.
    config = work/'settings.cfg'
    config.write_text('goal=32\ngames=3\nq_band=0.03\n')
    result = run('train', '--config', config, '--games', 4, '--print-config')
    assert 'games=4\n' in result.stdout
    assert not (work/'bad-alpha').exists()
    process = subprocess.Popen([str(binary), 'train', '--output', str(work/'interrupted'),
                                '--games', '1000', *common], stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True)
    first = process.stdout.readline()
    if not first:
        raise AssertionError(process.communicate())
    process.send_signal(signal.SIGTERM)
    stdout, stderr = process.communicate(timeout=120)
    assert process.returncode == 2, (first, stdout, stderr)
    interrupted = values(work/'interrupted/latest.state')
    stopped = int(interrupted['state_games'])
    assert 0 < stopped < 1000
    assert values(work/'interrupted/summary.cfg')['status'] == 'INTERRUPTED'
    run('resume', '--state', work/'interrupted/latest.state', '--games', stopped+2,
        '--output', work/'after-signal')
    run('train', '--output', work/'signal-reference', '--games', stopped+2, *common)
    assert digest(work/'after-signal'/f'checkpoint-{stopped+2}.pcn') == digest(work/'signal-reference'/f'checkpoint-{stopped+2}.pcn')
    for phase in ('validation', 'test'):
        folder = work/('interrupt-'+phase)
        log_path = work/('interrupt-'+phase+'.log')
        command = [str(binary), 'train', '--output', str(folder), '--games', '1',
                   '--goal', '32', '--checkpoint-interval', '0', '--log-interval', '1',
                   '--validation-games', '1000000000' if phase == 'validation' else '0',
                   '--test-games', '1000000000' if phase == 'test' else '0']
        with log_path.open('w') as log:
            process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT)
            try:
                deadline = time.monotonic()+30
                while 'evaluating='+phase not in log_path.read_text():
                    if process.poll() is not None or time.monotonic()>deadline:
                        raise AssertionError((phase, log_path.read_text()))
                    time.sleep(.02)
                process.send_signal(signal.SIGTERM)
                process.wait(timeout=15)
                assert process.returncode == 2, (phase, process.returncode, log_path.read_text())
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
        state = values(folder/'latest.state')
        expected_games = 0 if phase == 'validation' else 1
        assert int(state['state_games']) == expected_games
        assert values(folder/'summary.cfg')['status'] == 'INTERRUPTED'
        assert not (folder/'final.state').exists()
        if phase == 'test':
            run('resume', '--state', folder/'latest.state', '--games', 1,
                '--validation-games', 0, '--test-games', 2, '--output', work/'finish-test')
            finished = values(work/'finish-test/final.state')
            assert finished['state_games'] == '1'
            assert finished['state_updates'] == state['state_updates']
            assert finished['state_checkpoint_hash'] == state['state_checkpoint_hash']
            assert values(work/'finish-test/summary.cfg')['status'] == 'COMPLETE'
    if args.q_model:
        run('train', '--output', work/'qband', '--games', 2, '--policy', 'qband',
            '--q-model', args.q_model.resolve(), '--q-band', '.1', '--exploration-scope', 'candidates', *common)
        state = values(work/'qband/final.state')
        assert state['policy'] == 'qband' and state['exploration_scope'] == 'candidates'
        assert state['state_q_model_hash']
    print('PASS: uninterrupted/resumed weights match; curriculum, legacy checkpoints, metadata and CLI checks', work)


if __name__ == '__main__':
    main()

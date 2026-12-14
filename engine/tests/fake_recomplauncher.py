# Copyright (c) 2026 Koppile contributors (MIT).
"""Stands in for RecompLauncher on Windows (the SDK's sdk/tests/fake_launcher.py only does Unix sockets): makes the
named pipe, starts the engine with RL_SESSION set, answers hello with quiet, and prints every message it receives.

    python engine/tests/fake_recomplauncher.py --seconds 200 [--out msgs.jsonl] -- build/engine/koppile_engine.exe [args]

Exit code 0 when a hello arrived. The engine is stopped after --seconds.
"""
import _winapi, argparse, json, os, subprocess, sys, threading, time


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--seconds', type=float, default=60)
    ap.add_argument('--out')
    ap.add_argument('cmd', nargs=argparse.REMAINDER)
    a = ap.parse_args()
    cmd = a.cmd[1:] if a.cmd[:1] == ['--'] else a.cmd
    name = r'\\.\pipe\RecompLauncher-koppiletest-%d' % os.getpid()
    pipe = _winapi.CreateNamedPipe(name, _winapi.PIPE_ACCESS_DUPLEX,
                                   0,                       # byte type, byte read mode, blocking (all 0)
                                   1, 65536, 65536, 0, _winapi.NULL)
    got, t0 = [], time.time()

    def serve():
        try:
            _winapi.ConnectNamedPipe(pipe, False)
        except OSError:
            pass                                                # (connected before we waited: fine)
        buf = b''
        while True:
            try:
                data, _ = _winapi.ReadFile(pipe, 65536)
            except OSError:
                return
            if not data:
                return
            buf += data
            while b'\n' in buf:
                line, buf = buf.split(b'\n', 1)
                m = json.loads(line)
                m['_s'] = round(time.time() - t0, 1)
                got.append(m)
                print('launcher got:', json.dumps(m), flush=True)
                if m.get('t') == 'hello':
                    _winapi.WriteFile(pipe, b'{"t":"quiet"}\n')

    threading.Thread(target=serve, daemon=True).start()
    p = subprocess.Popen(cmd, env=dict(os.environ, RL_SESSION=name))
    try:
        p.wait(a.seconds)
    except subprocess.TimeoutExpired:
        p.kill()
    time.sleep(0.5)
    if a.out:
        with open(a.out, 'w') as f:
            for m in got:
                f.write(json.dumps(m) + '\n')
    kinds = {}
    for m in got:
        kinds[m['t']] = kinds.get(m['t'], 0) + 1
    print('message counts:', kinds)
    print('events:', [m['name'] + (' (earlier)' if m.get('earlier') else '') for m in got if m['t'] == 'event'])
    print('presence:', [m['text'] for m in got if m['t'] == 'presence'])
    return 0 if kinds.get('hello') else 1


if __name__ == '__main__':
    sys.exit(main())

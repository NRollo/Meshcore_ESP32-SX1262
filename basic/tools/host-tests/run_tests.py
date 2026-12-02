"""Builds the host harness with gcc and runs the protocol tests: python run_tests.py"""
import os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN = os.path.join(HERE, '..', '..', 'main')
SOURCES = ['mc_chat.c', 'mc_mesh.c', 'mc_packet.c', 'mc_crypto.c'] + \
          ['ed25519/' + f for f in ('fe.c', 'ge.c', 'keypair.c', 'key_exchange.c', 'sc.c', 'sha512.c', 'sign.c', 'verify.c')]

gcc = shutil.which('gcc') or shutil.which('cc')
if not gcc:
    sys.exit('gcc not found (on Windows use MSYS2 ucrt64 or MinGW)')

exe = os.path.join(HERE, 'harness.exe' if os.name == 'nt' else 'harness')
build = [gcc, '-O1', '-Wall', '-Wno-array-parameter', '-Wno-unused-function', '-I', os.path.join(HERE, 'stub'), '-I', MAIN,
         '-o', exe, os.path.join(HERE, 'harness.c')] + [os.path.join(MAIN, s) for s in SOURCES] + ['-lm']
subprocess.run(build, check=True)

text_exe = os.path.join(HERE, 'test_text.exe' if os.name == 'nt' else 'test_text')
subprocess.run([gcc, '-Wall', '-I', MAIN, '-o', text_exe, os.path.join(HERE, 'test_text.c'), os.path.join(MAIN, 'mc_text.c')], check=True)

status = 0
print('== test_text')
status |= subprocess.run([text_exe]).returncode
for test in ('test_basic.py', 'test_routing.py'):
    print('== ' + test)
    status |= subprocess.run([sys.executable, os.path.join(HERE, test)], cwd=HERE).returncode
sys.exit(status)

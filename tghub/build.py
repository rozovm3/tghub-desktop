"""TGHub for Windows: local build of TGHub.exe (x64).

Follows the official docs/building-win.md with Visual Studio 2022 and the
MSVC 14.44 toolset (the same v143 toolset the docs pick in VS 2026).
The build folder is the parent of this checkout: ..\\ThirdParty and
..\\Libraries hold the dependencies, as the official prepare script expects.

    python tghub\\build.py check      branch sits on the pinned official commit
    python tghub\\build.py prepare    build the dependencies (hours, once)
    python tghub\\build.py configure  CMake with our options and api_id/hash
    python tghub\\build.py build      TGHub.exe, Release (default) or Debug

api_id and api_hash are read from a file outside every repository, by
default ..\\TGHubPrivate\\api_credentials.txt (override with the
TGHUB_API_CREDENTIALS environment variable):

    api_id=1234567
    api_hash=0123456789abcdef0123456789abcdef

They are never printed. CMake keeps them in out\\CMakeCache.txt (ignored by
git) and they are compiled into TGHub.exe: don't publish the exe or out\\.
"""
import json
import os
import re
import subprocess
import sys

TGHUB = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TGHUB)
BUILD_PATH = os.path.dirname(REPO)
PINS = json.load(open(os.path.join(TGHUB, 'pins.json'), encoding='utf-8'))

# Our options on top of the official ones: no updater (it would fetch
# builds from servers that aren't ours to trust and replace TGHub with
# official Telegram) and no crash reports (they go to tdesktop.com).
OPTIONS = [
    '-D', 'DESKTOP_APP_DISABLE_AUTOUPDATE=ON',
    '-D', 'DESKTOP_APP_DISABLE_CRASH_REPORTS=ON',
]


def fail(message):
    print('[TGHub] ERROR: ' + message)
    sys.exit(1)


def git(*args):
    return subprocess.run(
        ['git', '-C', REPO] + list(args),
        capture_output=True, text=True, check=True).stdout.strip()


def vcvars():
    vswhere = os.path.join(
        os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
        'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.isfile(vswhere):
        fail('Visual Studio not found (no vswhere.exe).')
    paths = subprocess.run(
        [vswhere, '-products', '*', '-version', '[17.0,18.0)',
         '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
         '-property', 'installationPath'],
        capture_output=True, text=True).stdout.splitlines()
    paths = [path.strip() for path in paths if path.strip()]
    if not paths:
        fail('Visual Studio 2022 with C++ tools not found.')
    path = os.path.join(
        paths[0], 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
    if not os.path.isfile(path):
        fail('vcvars64.bat not found: ' + path)
    return path


def run_in_vs(command, cwd):
    """Runs a cmd.exe command line in the x64 developer environment."""
    # vcvars64.bat may change the current folder, so go back to cwd.
    full = 'call "%s" -vcvars_ver=%s >nul && cd /d "%s" && %s' % (
        vcvars(), PINS['msvc_toolset'], cwd, command)
    # English compiler output: ffmpeg's configure looks for "Microsoft"
    # at the start of a line to detect MSVC.
    env = dict(os.environ, VSLANG='1033')
    result = subprocess.run(full, shell=True, cwd=cwd, env=env)
    if result.returncode != 0:
        fail('command failed with code %d.' % result.returncode)


def check():
    pinned = PINS['telegram_commit']
    if subprocess.run(['git', '-C', REPO, 'merge-base', '--is-ancestor',
                       pinned, 'HEAD']).returncode != 0:
        fail('HEAD is not on top of the pinned commit %s (%s).'
             % (pinned[:10], PINS['tag']))
    print('[TGHub] Official base: %s %s' % (PINS['tag'], pinned))
    print('[TGHub] Our commits:')
    print(git('log', '--oneline', '--reverse', pinned + '..HEAD'))
    dirty = git('submodule', 'status')
    moved = [line for line in dirty.splitlines() if line.startswith('+')]
    if moved:
        fail('submodules are not at the pinned commits:\n' + '\n'.join(moved))


def credentials():
    path = os.environ.get('TGHUB_API_CREDENTIALS') or os.path.join(
        BUILD_PATH, 'TGHubPrivate', 'api_credentials.txt')
    if not os.path.isfile(path):
        fail('no api credentials file: %s\n'
             'Create it with two lines, api_id=... and api_hash=...' % path)
    inside = os.path.normcase(os.path.abspath(path)).startswith(
        os.path.normcase(REPO) + os.sep)
    if inside:
        fail('the credentials file must be outside the repository.')
    values = {}
    for line in open(path, encoding='utf-8-sig'):
        match = re.match(r'\s*(api_id|api_hash)\s*=\s*(\S+)\s*$', line)
        if match:
            values[match.group(1)] = match.group(2)
    api_id = values.get('api_id', '')
    api_hash = values.get('api_hash', '')
    if not re.fullmatch(r'[1-9][0-9]*', api_id):
        fail('api_id in %s is missing or not a number.' % path)
    if not re.fullmatch(r'[0-9a-fA-F]{32}', api_hash):
        fail('api_hash in %s is missing or not 32 hex digits.' % path)
    print('[TGHub] api credentials: %s (values not shown)' % path)
    return api_id, api_hash


def prepare():
    if os.environ.get('MSYSTEM'):
        # Makefiles call Windows find.exe, Git Bash puts its own first.
        fail('run it from cmd or PowerShell, not Git Bash or MSYS2.')
    script = os.path.join(REPO, 'Telegram', 'build', 'prepare', 'prepare.py')
    run_in_vs('python "%s" silent' % script, BUILD_PATH)
    check_rust_bundle()


def check_rust_bundle():
    # RUSTSEC-2026-0620: curve25519-dalek's AVX-512 backend is compiled only
    # by a nightly rustc; the pinned stable toolchain never builds it. Fail
    # if it ever reaches the archive (its symbol names are in the .lib).
    lib = os.path.join(BUILD_PATH, 'Libraries', 'win64', 'tdesktop_rust',
                       'out', 'lib', 'tdesktop_rust.lib')
    if not os.path.isfile(lib):
        return
    data = open(lib, 'rb').read()
    for name in re.findall(rb'[\x21-\x7e]*curve25519_dalek[\x21-\x7e]*', data):
        if b'avx512' in name or b'ifma' in name:
            fail("curve25519-dalek's AVX-512 backend is in tdesktop_rust.lib"
                 ' (RUSTSEC-2026-0620).')
    print('[TGHub] tdesktop_rust.lib: no curve25519-dalek AVX-512 code.')


def configure():
    check()
    api_id, api_hash = credentials()
    arguments = ['x64', '-D', 'TDESKTOP_API_ID=' + api_id,
                 '-D', 'TDESKTOP_API_HASH=' + api_hash] + OPTIONS
    run_in_vs('call "%s" %s' % (
        os.path.join(REPO, 'Telegram', 'configure.bat'),
        ' '.join(arguments)),
              os.path.join(REPO, 'Telegram'))


def build(config='Release'):
    if config not in ('Release', 'Debug'):
        fail('configuration must be Release or Debug.')
    if not os.path.isfile(os.path.join(REPO, 'out', 'CMakeCache.txt')):
        configure()
    # Each compiler takes 1-3 GB with the precompiled header: a few at a
    # time, or a 16 GB machine runs out of memory (C1060, C3859).
    check_rust_bundle()
    jobs = int(os.environ.get('TGHUB_JOBS', '4'))
    run_in_vs('cmake --build out --config %s --target Telegram'
              ' -- /m:1 /p:CL_MPCount=%d' % (config, jobs), REPO)
    exe = os.path.join(REPO, 'out', config, 'TGHub.exe')
    if not os.path.isfile(exe):
        fail('build finished but %s is missing.' % exe)
    print('[TGHub] Built: ' + exe)


def main():
    args = sys.argv[1:] or ['build']
    command, rest = args[0], args[1:]
    if command == 'check':
        check()
    elif command == 'prepare':
        prepare()
    elif command == 'configure':
        configure()
    elif command == 'build':
        build(*rest)
    else:
        fail('unknown command: ' + command)


if __name__ == '__main__':
    main()

'''
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
'''
import sys, os, re

sys.dont_write_bytecode = True
scriptPath = os.path.dirname(os.path.realpath(__file__))
sys.path.append(scriptPath + '/../cmake')
import run_cmake
sys.path.append(scriptPath + '/build')
import qt_version
from build_target import BuildTargetError, parse_build_arguments

executePath = os.getcwd()
def finish(code):
    global executePath
    os.chdir(executePath)
    sys.exit(code)

def error(message):
    print('[ERROR] ' + message)
    finish(1)

if sys.platform == 'win32' and 'COMSPEC' not in os.environ:
    error('COMSPEC environment variable is not set.')

scriptName = os.path.basename(scriptPath)

officialTarget = ''
officialTargetFile = scriptPath + '/build/target'
if os.path.isfile(officialTargetFile):
    with open(officialTargetFile, 'r') as f:
        for line in f:
            officialTarget = line.strip()

try:
    buildTarget, arguments = parse_build_arguments(
        sys.argv[1:], allow_implicit=bool(officialTarget))
except BuildTargetError as exception:
    error(str(exception))

arch = ''
if officialTarget in ['win', 'uwp']:
    arch = 'x86'
elif officialTarget in ['win64', 'uwp64']:
    arch = 'x64'
elif officialTarget in ['winarm', 'uwparm']:
    arch = 'arm'

if buildTarget:
    if officialTarget:
        error('Official build targets cannot be combined with --target.')
    arch = buildTarget.arch
if not qt_version.resolve(arch, buildTarget.qt_major if buildTarget else None):
    error('Unsupported platform.')

if officialTarget != '':
    officialApiIdFile = scriptPath + '/../../DesktopPrivate/custom_api_id.h'
    if not os.path.isfile(officialApiIdFile):
        error('DesktopPrivate/custom_api_id.h not found.')
    with open(officialApiIdFile, 'r') as f:
        for line in f:
            apiIdMatch = re.search(r'ApiId\s+=\s+(\d+)', line)
            apiHashMatch = re.search(r'ApiHash\s+=\s+"([a-fA-F\d]+)"', line)
            if apiIdMatch:
                arguments.append('-DTDESKTOP_API_ID=' + apiIdMatch.group(1))
            elif apiHashMatch:
                arguments.append('-DTDESKTOP_API_HASH=' + apiHashMatch.group(1))
    if arch:
        arguments.append(arch)
elif buildTarget and buildTarget.target_platform == 'windows':
    cmakeArchToken = {
        'x86': 'x86',
        'x64': 'x64',
        'arm64': 'arm',
    }[buildTarget.arch]
    arguments.append(cmakeArchToken)
    if buildTarget.arch == 'arm64' and not any(a.startswith('-T') for a in arguments):
        arguments.append('-T v143')
    if buildTarget.is_windows_arm64_cross:
        # Visual Studio's ARM64 generator does not set CMAKE_CROSSCOMPILING
        # on an AMD64 host by itself. Set it only for an actual cross build.
        arguments.append('-DCMAKE_SYSTEM_NAME:STRING=Windows')
        arguments.append('-DCMAKE_SYSTEM_PROCESSOR:STRING=ARM64')
    if not any(a.startswith('-DDESKTOP_APP_SPECIAL_TARGET=') for a in arguments):
        arguments.append('-DDESKTOP_APP_SPECIAL_TARGET=' + buildTarget.special_target)
    if not any(a.startswith('-DDESKTOP_APP_LIBS_LOC') for a in arguments):
        libsRoot = os.path.realpath(os.path.join(scriptPath, '..', '..', 'Libraries', buildTarget.key))
        arguments.append('-DDESKTOP_APP_LIBS_LOC:PATH=' + libsRoot)
    arguments.append('-DDESKTOP_APP_BUILD_TARGET:STRING=' + buildTarget.target)
    arguments.append('-DDESKTOP_APP_BUILD_MODE:STRING=' + buildTarget.mode)
    arguments.append('-DDESKTOP_APP_QT_MAJOR:STRING=' + str(buildTarget.qt_major))

finish(run_cmake.run(scriptName, arguments, buildTarget.key if buildTarget else ''))

import sys, os
from qt_versions import version_for_major

def resolve(arch, qt_major = None):
    if qt_major is None:
        qt_major = 6
    if qt_major != 6:
        return False
    os.environ['QT'] = version_for_major(6)
    return True

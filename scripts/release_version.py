"""Read the version shared by the app and the release tooling."""
import re

HEADER = 'resource/app_version.h'
VERSION = re.compile(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-beta\.([1-9][0-9]*))?')


def read_version(header):
    definition = re.search(r'^#define LG_APPLICATION_VERSION "([^"]+)"$', header, re.MULTILINE)
    version = definition.group(1) if definition else ''
    match = VERSION.fullmatch(version)
    if not match or any(len(part) > 5 or int(part) > 65535 for part in match.groups() if part):
        raise ValueError(f'Invalid release version in {HEADER}')
    return version


def arch_version(version):
    return version.replace('-beta.', 'beta')

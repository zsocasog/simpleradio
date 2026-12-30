"""Optimize only the FAAD translation unit for the S3, retaining IEEE math."""
from pathlib import Path

Import('env')


def optimize_faad(build, node):
    source = Path(node.srcnode().get_abspath())
    if source.parts[-5:] != ('ESP32-audioI2S', 'src', 'aac_decoder', 'libfaad', 'neaacdec.cpp'):
        return node
    # Do not let the optimizer pull large nested FFT workspaces into callers
    # on the small decoder task stack. Keep the .su file for stack audits.
    flags = [*build.get('CCFLAGS', []), '-O2', '-fno-inline-functions',
             '-fno-inline-small-functions', '-fstack-usage']
    return build.Object(node, CCFLAGS=flags)


env.AddBuildMiddleware(optimize_faad, '*neaacdec.cpp')

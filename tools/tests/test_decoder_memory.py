"""Verify the pinned backports and exercise the resulting C++ with the S3 compiler."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import patch_audio_decoder_memory as patch

SRC = ROOT / '.pio/libdeps/esp32-s3-devkitc1-n16r8/ESP32-audioI2S/src'


def function(text, signature):
    return re.search(r'(?ms)^' + re.escape(signature) + r'.*?^}', text).group()


class DecoderMemoryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.before, cls.after = {}, {}
        for name, changes in patch.FILES.items():
            text = (SRC / name).read_text(encoding='utf-8')
            cls.after[name] = patch.patch_source(name, text)
            for _, _, edits in changes:
                for old, new in edits:
                    text = text.replace(new, old)
            cls.before[name] = text

    def test_patches_are_reversible_and_idempotent(self):
        for name, original in self.before.items():
            with self.subTest(name=name):
                patched = self.after[name]
                self.assertNotEqual(patched, original)
                self.assertEqual(patch.patch_source(name, original), patched)
                self.assertEqual(patch.patch_source(name, patched.replace('\n', '\r\n')), patched)
                for _, _, edits in patch.FILES[name]:
                    for old, new in edits:
                        self.assertEqual(patched.count(new), 1)
                        patched = patched.replace(new, old)
                self.assertEqual(patched, original)

    def test_unfamiliar_or_duplicate_source_is_rejected(self):
        for name, changes in patch.FILES.items():
            for signature, _, _ in changes:
                text = self.before[name]
                block = function(text, signature) if signature else text
                for replacement in ('', block + '\n' + block, block.replace('{', '{ /* changed */', 1)):
                    with self.subTest(name=name, signature=signature), self.assertRaises(RuntimeError):
                        patch.patch_source(name, text.replace(block, replacement))

    def test_partial_cleanup_rejected_before_writing_other_files(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name, original in self.before.items():
                target = root / name
                target.parent.mkdir(parents=True, exist_ok=True)
                if name.endswith('neaacdec.cpp'):
                    old, new = patch.AAC_END[2][0]
                    original = original.replace(old, new)
                target.write_text(original, encoding='utf-8')
            with self.assertRaisesRegex(RuntimeError, 'partial patch'):
                patch.apply_patches(root)
            self.assertEqual((root / 'Audio.cpp').read_text(encoding='utf-8'), self.before['Audio.cpp'])

    def test_output_capacity_follows_interleaved_allocation(self):
        source = self.after['Audio.cpp']
        self.assertIn('std::make_unique<FlacDecoder>(*this, m_outBuff.size() / sizeof(int32_t))', source)
        self.assertIn('m_decoder->decode(data, &m_sbyt.bytesLeft, m_outBuff.get())', source)
        self.assertNotIn('FLAC_MAX_OUTBUFFSIZE', self.after['flac_decoder/flac_decoder.h'])
        self.assertIn('ps_ptr<int32_t>          m_outBuff;', (SRC / 'Audio.h').read_text(encoding='utf-8'))

    def test_realtime_paths(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        zig = ROOT / '.pio/tests/host-tools/ziglang/zig.exe'
        if compiler:
            cmd = [compiler]
        elif zig.is_file():
            cmd = [str(zig), 'c++']
        else:
            self.skipTest('Host C++ compiler required')
        audio = self.after['Audio.cpp']
        aac = self.after['aac_decoder/aac_decoder.cpp']
        pcm = self.after['aac_decoder/libfaad/neaacdec.cpp']
        self.assertIn('hInfo->samples = frame_len * output_channels;', pcm)
        self.assertIn('hInfo->samples *= 2;', pcm)
        self.assertIn('m_validSamples = m_frameInfo.samples;', aac)
        self.assertIn('m_validSamples = m_decoder->getOutputSamples() / getChannels();', audio)
        copy = patch.AAC_OUTPUT[2][0][1]
        self.assertIn(copy, aac)
        fixture = Path(__file__).with_name('audio_realtime.cpp.in').read_text(encoding='utf-8')
        fixture = (fixture.replace('@TS@', function(audio, patch.TS_PUMP[0]).replace('Audio::', ''))
                   .replace('@TASK@', function(audio, patch.AUDIO_TASK[0]).replace('Audio::', ''))
                   .replace('@COPY@', copy))
        work = ROOT / '.pio/tests'
        with tempfile.TemporaryDirectory(dir=work) as directory:
            test = Path(directory) / 'realtime.cpp'
            exe = test.with_suffix('.exe' if os.name == 'nt' else '')
            test.write_text(fixture, encoding='utf-8')
            result = subprocess.run([*cmd, '-std=c++17', '-O2', test, '-o', exe],
                                    capture_output=True, text=True, timeout=180,
                                    env={**os.environ, 'ZIG_LOCAL_CACHE_DIR': str(work / 'zig-local'),
                                         'ZIG_GLOBAL_CACHE_DIR': str(work / 'zig-cache')})
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            subprocess.run([exe], check=True, timeout=5)

    def test_s3_decoder_functions(self):
        compiler = shutil.which('xtensa-esp32s3-elf-g++')
        if not compiler:
            compiler = Path.home() / '.platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-g++.exe'
            if not compiler.is_file():
                self.skipTest('Install the project PlatformIO S3 toolchain')
        flac = self.after['flac_decoder/flac_decoder.cpp']
        decode = function(flac, patch.OUTPUT[0]).replace('FlacDecoder::', '')
        # The static counter becomes a fixture member to permit constant evaluation.
        decode = decode.replace('static int32_t sbl = 0;', '')
        allocate = function(flac, patch.WORKSPACE[0])
        allocate = allocate[allocate.index('    m_offset = 0;'):allocate.rindex('}')]
        cleanup = function(self.after['aac_decoder/libfaad/neaacdec.cpp'], patch.AAC_END[0])
        constructor = re.search(r'FlacDecoder\(Audio&.*', self.after['flac_decoder/flac_decoder.h']).group()
        fixture = Path(__file__).with_name('decoder_memory.cpp.in').read_text(encoding='utf-8')
        fixture = (fixture.replace('@CONSTRUCTOR@', 'constexpr ' + constructor)
                   .replace('@DECODE@', 'constexpr ' + decode)
                   .replace('@ALLOCATE@', allocate)
                   .replace('@AAC_CLEANUP@', 'constexpr ' + cleanup.replace('NeaacDecoder::', '')))
        work = ROOT / '.pio/tests/decoder-memory'
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=work) as directory:
            test = Path(directory) / 'decoder.cpp'
            test.write_text(fixture, encoding='utf-8')
            for flags in ([], ['-DCHECK_AAC'], ['-DCHECK_AAC', '-DFIXED_POINT']):
                with self.subTest(flags=flags):
                    result = subprocess.run([compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror',
                                             '-fconstexpr-ops-limit=100000000', '-fsyntax-only', *flags, test],
                                            capture_output=True, text=True, timeout=100)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()

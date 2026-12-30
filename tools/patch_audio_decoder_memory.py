"""Backport decoder fixes and bound the work per audio pass on 6f44f0a.

Keep the radio's existing network, PCM and I2S interfaces. Verify complete
functions (or the FLAC header) before changing any installed source file.
"""
import hashlib
from pathlib import Path
import re


# Output is always interleaved stereo, including mono FLAC. Capture the number
# of allocated int32_t words when the decoder is created after setPinout().
FACTORY = (
    'std::unique_ptr<Decoder> Audio::createDecoder(',
    '032a77f8a698a1f79d081e92507f399974f1880691de66cab90b156ca63920eb',
    [('std::make_unique<FlacDecoder>(*this)',
      'std::make_unique<FlacDecoder>(*this, m_outBuff.size() / sizeof(int32_t))')],
)
HEADER = (
    None,
    '29ed58c1244ef906fd0d49229b3060ee9ebd0142e7f4cc05a2306dcf97113e72',
    [('FlacDecoder(Audio& audioRef) : Decoder(audioRef), audio(audioRef) {}',
      'FlacDecoder(Audio& audioRef, size_t outputWords) : Decoder(audioRef), audio(audioRef), m_outputFrames(outputWords / 2) {}'),
     ('#define FLAC_MAX_OUTBUFFSIZE 4096 * 2', '    const size_t m_outputFrames;')],
)

# bb6ca07. The caller advances the input ring between partial outputs. Rebase
# the bit reader before consuming the footer, including across a ring wrap.
OUTPUT = (
    'int8_t FlacDecoder::decodeNative(',
    '54ef8475a29b1188274f97e30f61936385aa399f9bdc53d1fe382c09865227c5',
    [('''    if (m_flacStatus != OUT_SAMPLES) {
        m_rIndex = 0;
        m_flacInptr = inbuf;
    }''',
      '''    m_rIndex = 0;
    m_flacInptr = inbuf;'''),
     ('''        uint32_t blockSize;
        if (m_numOfOutSamples - m_offset > FLAC_MAX_OUTBUFFSIZE) {
            blockSize = FLAC_MAX_OUTBUFFSIZE;
            m_flacValidSamples = FLAC_MAX_OUTBUFFSIZE;
        } else {
            blockSize = m_numOfOutSamples - m_offset;
            m_flacValidSamples = blockSize;
        }''',
      '''        if (!outbuf || !m_outputFrames || m_offset >= m_numOfOutSamples) {
            m_flacValidSamples = 0;
            return FLAC_ERR;
        }
        const int32_t blockSize = std::min<size_t>(m_numOfOutSamples - m_offset, m_outputFrames);
        m_flacValidSamples = blockSize;'''),
     ('((m_flacValidSamples * 2) * FLACMetadataBlock->numChannels)',
      '((m_numOfOutSamples * 2) * FLACMetadataBlock->numChannels)')],
)

# 8d0b693. ps_ptr stores bytes rounded up to 16. Keep the same zero-initialized
# contents as calloc_array even when an incomplete frame leaves data unwritten.
WORKSPACE = (
    'int8_t FlacDecoder::decodeFrame(',
    '59bebb490ccfadfcedcacc1176ae9c22fc2fe9b8e94c7ad3009aefdf67e5594b',
    [('''    for (int32_t i = 0; i < FLAC_MAX_CHANNELS; i++) {
        if (m_samplesBuffer[i].size() == m_numOfOutSamples) continue;''',
      '''    m_offset = 0;
    const size_t bytes = (m_numOfOutSamples * sizeof(int64_t) + 15U) & ~size_t(15);
    for (int32_t i = 0; i < FLAC_MAX_CHANNELS; i++) {
        if (m_samplesBuffer[i].valid() && m_samplesBuffer[i].size() == bytes) {
            m_samplesBuffer[i].clear();
            continue;
        }''')],
)

# 63e44bd. Fixed-point builds borrow static tables. Only the floating-point
# branch of cffti() owns a separately allocated table.
AAC_INIT = (
    'void NeaacDecoder::cffti(',
    '1297ed70270449a79d1e28facb59411f9d98de575181a8bc31885ad2f629e82e',
    [],
)
AAC_END = (
    'void NeaacDecoder::faad_mdct_end(',
    '781a8716b84214ecab52e6c736a888c26511c98f704fd4a44aa3f9cc92450c9c',
    [(f'            m_ccft{n}.reset();',
      f'''#ifndef FIXED_POINT
            if (m_ccft{n}) faad_free(&m_ccft{n}->tab);
#endif
            m_ccft{n}.reset();''') for n in (256, 1024, 2048)],
)

# FAAD counts interleaved words. Audio::sendBytes already divides that count
# by the number of channels. Reading twice as many words also dirtied a second
# half of the PSRAM output buffer which I2S never consumed.
AAC_OUTPUT = (
    'int32_t AACDecoder::decode(',
    '9af387019d1a8be83435c210dd1b99b42b2c9623400e6e85596cab92c6d64765',
    [('for (int i = 0; i < m_validSamples * 2; i++) { outbuf[i] = m_out16[i] << 16; }',
      '''const int16_t* const pcm = m_out16.get();
            for (size_t i = 0; i < m_validSamples; ++i) {
                outbuf[i] = static_cast<int32_t>(pcm[i]) * 65536;
            }''')],
)

# S3 ROUND.S rounds to nearest-even in one instruction. Only use it on the
# already clipped 16-bit path. Preserve FAAD's CLIP and other output formats.
AAC_PCM = (
    'void NeaacDecoder::to_PCM_16bit(',
    'e16a49c9dbbd22b266de75c5034310f9ac7161befbc4559cf22a9591d21875dc',
    [('uint8_t  ch, ch1;', '''const auto roundPcm = [](real_t value) -> int16_t {
#if defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(USE_DOUBLE_PRECISION)
        int32_t result;
        __asm__("round.s %0, %1, 0" : "=a"(result) : "f"(value));
        return static_cast<int16_t>(result);
#else
        return static_cast<int16_t>(lrintf(value));
#endif
    };
    uint8_t  ch, ch1;'''),
     *[(f'(*sample_buffer)[{index}] = (int16_t)lrintf({arg});',
        f'(*sample_buffer)[{index}] = roundPcm({arg});')
       for index, arg in [('i', 'inp'), ('(i * channels) + ch', 'inp')]],
     ('''(*sample_buffer)[(i * 2) + 0] = (int16_t)lrintf(inp0);
                    (*sample_buffer)[(i * 2) + 1] = (int16_t)lrintf(inp0);''',
      '''const int16_t mono = roundPcm(inp0);
                    (*sample_buffer)[(i * 2) + 0] = mono;
                    (*sample_buffer)[(i * 2) + 1] = mono;'''),
     ('''(*sample_buffer)[(i * 2) + 0] = (int16_t)lrintf(inp0);
                    (*sample_buffer)[(i * 2) + 1] = (int16_t)lrintf(inp1);''',
      '''(*sample_buffer)[(i * 2) + 0] = roundPcm(inp0);
                    (*sample_buffer)[(i * 2) + 1] = roundPcm(inp1);''')],
)

# Bound bursts while preserving partial packets, content length and chunked
# transfer handling. A stale true flag could spin on an empty TLS socket.
TS_PUMP = (
    'void Audio::processWebStreamTS(',
    'e269ca0fc096fc1ee6433c3c771237e69a27a9b8dafe6ddaa1d98f29728bc6da',
    [('nextRound:\n    uint32_t availableBytes',
      '''uint8_t packetsLeft = 8;
nextRound:
    m_pwsst.f_nextRound = false;
    uint32_t availableBytes'''),
     ('if (m_pwsst.f_nextRound) { goto nextRound; }',
      'if (m_pwsst.f_nextRound && --packetsLeft) { goto nextRound; }')],
)

# A one-tick wait can expire immediately at a tick boundary. After expensive
# AAC work, occasionally leave a full tick for IDLE0 and the network stack.
# Never sleep inside the decoder mutex or change watchdog configuration.
AUDIO_TASK = (
    'void Audio::audioTask()',
    'd0c1bd7d1a6be0883a2bc20cffee57619a13d65bb337dd87976176259f2e3f7f',
    [('''    while (m_f_audioTaskIsRunning) {
        vTaskDelay(1 / portTICK_PERIOD_MS); // periodically every x ms
        if (m_f_I2S_init) performAudioTask();''',
      '''    TickType_t lastBreak = xTaskGetTickCount();
    TickType_t waitTicks = 1;
    while (m_f_audioTaskIsRunning) {
        vTaskDelay(waitTicks);
        waitTicks = 1;
        const TickType_t start = xTaskGetTickCount();
        if (m_f_I2S_init) performAudioTask();
        const TickType_t now = xTaskGetTickCount();
        if (m_codec == CODEC_AAC && now - start >= pdMS_TO_TICKS(20) &&
            now - lastBreak >= pdMS_TO_TICKS(125)) {
            lastBreak = now;
            waitTicks = 2;
        }''')],
)

FILES = {
    'Audio.cpp': (FACTORY, TS_PUMP, AUDIO_TASK),
    'flac_decoder/flac_decoder.h': (HEADER,),
    'flac_decoder/flac_decoder.cpp': (OUTPUT, WORKSPACE),
    'aac_decoder/aac_decoder.cpp': (AAC_OUTPUT,),
    'aac_decoder/libfaad/neaacdec.cpp': (AAC_INIT, AAC_END, AAC_PCM),
}


def patch_source(name, source):
    source = source.replace('\r\n', '\n')
    for signature, digest, edits in FILES[name]:
        start, end = 0, len(source)
        if signature:
            matches = list(re.finditer(r'(?ms)^' + re.escape(signature) + r'.*?^}', source))
            if len(matches) != 1:
                raise RuntimeError(f'Decoder memory: missing or duplicate {signature}')
            start, end = matches[0].span()
        block = original = source[start:end]
        for old, new in edits:
            original = original.replace(new, old)
        if hashlib.sha256(original.encode()).hexdigest() != digest:
            raise RuntimeError(f'Decoder memory: unfamiliar source in {signature or name}')
        patched = original
        for old, new in edits:
            if patched.count(old) != 1:
                raise RuntimeError(f'Decoder memory: ambiguous edit in {signature or name}')
            patched = patched.replace(old, new)
        if block not in (original, patched):
            raise RuntimeError(f'Decoder memory: partial patch in {signature or name}')
        source = source[:start] + patched + source[end:]
    return source


def apply_patches(root):
    # patch_audio_flac_prediction.py already verifies ps_ptr's byte semantics.
    changes = {}
    for name in FILES:
        path = root / name
        source = path.read_text(encoding='utf-8')
        patched = patch_source(name, source)
        if patched != source:
            changes[path] = patched
    for path, patched in changes.items():
        path.write_text(patched, encoding='utf-8', newline='\n')


if 'Import' in globals():
    Import('env')
    if not env.IsIntegrationDump() and 'clean' not in globals().get('COMMAND_LINE_TARGETS', []):
        apply_patches(Path(env.subst('$PROJECT_LIBDEPS_DIR')) / env.subst('$PIOENV') / 'ESP32-audioI2S/src')
        print('SimpleRadio audio: FLAC bounds, AAC cleanup/PCM and bounded HLS/audio work verified')

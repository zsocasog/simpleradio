"""Guard the pinned network hooks, retry ownership and HLS FLAC adapter."""
import hashlib
from pathlib import Path
import re
import shutil

INCLUDE = '#include "SimpleRadioAudioNetwork.h"\n'
PATCHES = {
    'void Audio::setConnectionTimeout(': (
        '732787dcf4a8ada041536389d9910d5ac19927cca63bb27e24946aeeeb7091d6',
        ('    if (timeout_ms_ssl) m_timeout_ms_ssl = timeout_ms_ssl;\n',
         '    if (timeout_ms_ssl) m_timeout_ms_ssl = timeout_ms_ssl;\n'
         '    // SimpleRadio: bound the actual TCP and TLS waits, not only reads.\n'
         '    client.setConnectionTimeout(m_timeout_ms);\n'
         '    clientsecure.setConnectionTimeout(m_timeout_ms_ssl);\n'
         '    clientsecure.setHandshakeTimeout((max<uint32_t>(6000, m_timeout_ms_ssl) + 999) / 1000);\n')),
    'bool Audio::connecttohost(': (
        '046dbf8b9edc1b954a30ab4d3ae1d69b949e814137e648cf572acea376cd4d29',
        ('    ps_ptr<char> c_host = host; // copy of host\n',
         '    if (!SimpleRadioAudio::serviceNetwork(true)) { stopSong(); return false; }\n'
         '    ps_ptr<char> c_host = host; // copy of host\n')),
    'bool Audio::httpPrint(': (
        'a8c39b0f470110206f33a29697479be58cfe0b6f15be81dd96065a24f9de4913',
        ('    ps_ptr<char> c_host = host; // copy of host\n',
         '    if (!SimpleRadioAudio::serviceNetwork(true)) { stopSong(); return false; }\n'
         '    ps_ptr<char> c_host = host; // copy of host\n')),
    'bool Audio::parseHttpResponseHeader(': (
        'c4acdafb9b9a4341e3d8466fe8bf438bf4c86211689ac546177d534fe79d7728',
        ('    while (true) { // read the header first and store it in m_httpRespHdrBuff\n',
         '    while (true) { // read the header first and store it in m_httpRespHdrBuff\n'
         '        if (!SimpleRadioAudio::serviceNetwork()) {\n'
         '            m_f_timeout = false;\n'
         '            m_f_running = false;\n'
         '            m_client->stop();\n'
         '            return false;\n'
         '        }\n')),
}


# Let AudioPlayer own every retry (including failures in the decoder task).
# Ordinary HLS playlist refreshes are part of playback, not reconnections.
EXTRA = {
    'uint32_t Audio::stopSong(': (
        '9165ee632f5f36bde4cacdfb26c994f84f371b47a4af205732f1d2833eed07ca',
        [('uint32_t Audio::stopSong() {',
          'uint32_t Audio::stopSong() {\n    SimpleRadioAudio::selectFlacSocket(0, 0);')]),
    'void Audio::setDefaults(': (
        'fab345cb3aa6449cd52b4d5dfa427fe13ac75a082422d1c012413bf51c628e41',
        [('    stopSong();\n    initInBuff();',
          '    stopSong();\n    SimpleRadioFlac::stream = {};\n    m_pwsHLS.ID3Buff.reset();\n    initInBuff();')]),
    'void Audio::loop(': (
        '73a46b8e2d6dc76498606be47c43e04f2899764eae5b9b154471bfb81c56995e',
        [('''                    if (m_f_timeout && m_lVar.count < 3) {
                        m_f_timeout = false;
                        m_lVar.count++;
                        connecttohost(m_lastHost.get());
                    }''',
          '                    stopSong(); // SimpleRadio: HTTP failure'),
         ('''                    if (m_lVar.count < 3) {
                        m_lVar.count++;
                        connecttohost(m_lastHost.get());
                    } else {
                        stopSong();
                    }''',
          '                    stopSong(); // SimpleRadio: HLS failure'),
         ('''                if (readPlayListData())
                    break;
                else { // readPlayListData == false means connect to m3u8 URL
                    httpPrint(m_m3u8_host.get());
                    m_dataMode = HTTP_RESPONSE_HEADER; // we have a new playlist now
                    break;
                }''',
          '                if (!readPlayListData()) stopSong();\n                break;'),
         ('case AUDIO_PLAYLISTINIT: readPlayListData(); break;',
          'case AUDIO_PLAYLISTINIT: if (!readPlayListData()) stopSong(); break;'),
         ('                host = parsePlaylist_M3U8();',
          '                host = parsePlaylist_M3U8();\n                if (!m_f_running) return;')]),
    'uint32_t Audio::decodeError(': (
        '4582366d803948b962637ee53e9df84d66269e0b48ba7a6e588d0b81c41274da',
        [('            connecttohost(m_lastHost.get());',
          '            SimpleRadioAudio::restartRequested.store(true); // decoder')]),
    'boolean Audio::streamDetection(': (
        '294407fb4af2ad7b4da4b3bcba5a72a7d788860db76da7b90a3cf6a7bf2109a1',
        [('        connecttohost(m_lastHost.get());',
          '        SimpleRadioAudio::restartRequested.store(true); // stream lost')]),
    'bool Audio::parseHttpResponseHeader(': (None, [
        ('                connecttohost(m_lastHost.c_get());\n                return true;',
         '                return false; // alternate user agent on next scheduled retry'),
        ('    if (m_codec != CODEC_NONE) {\n        m_dataMode = AUDIO_DATA;',
         '    if (m_codec != CODEC_NONE && !(SimpleRadioFlac::stream.ready && m_expectedPlsFmt == FORMAT_M3U8)) {\n'
         '        m_dataMode = AUDIO_DATA;')]),
    'bool Audio::httpPrint(': (None, [
        ('    if (extension.ends_with_icase(".mp3"))',
         '    if (m_playlistFormat == FORMAT_M3U8 && (SimpleRadioFlac::stream.loading ||\n'
         '        (SimpleRadioFlac::stream.ready && extension.ends_with_icase(".m4s"))))\n'
         '        m_expectedCodec = CODEC_FLAC;\n'
         '    else if (extension.ends_with_icase(".mp3"))')]),
    'bool Audio::parseContentType(': (
        '1288d7962fd517d19f1faa9ae7940865d10547222a4fdd1ddc23dff20eab3a57',
        [('    m_codec = CODEC_NONE;',
          '    if (!SimpleRadioFlac::stream.ready) m_codec = CODEC_NONE;'),
         ('    // exam for invalid content types',
          '''    if (m_expectedCodec == CODEC_FLAC && m_playlistFormat == FORMAT_M3U8 &&
        (SimpleRadioFlac::stream.loading || SimpleRadioFlac::stream.ready) &&
        (ct == "video/mp4" || ct == "audio/mp4" || ct == "application/octet-stream")) ct_val = CT_FLAC;
    // exam for invalid content types''')]),
    'ps_ptr<char> Audio::parsePlaylist_M3U8(': (
        'ef6f4c2d62b69e63c6a2eed5c440b0ce63bebdb59dc7dae0697c159bc99340fb',
        [('            prepare_first_m3u8_url(m_playlistBuff);',
          '''            prepare_first_m3u8_url(m_playlistBuff);
            if (!SimpleRadioFlac::stream.ready && !m_linesWithURL.empty() && m_linesWithURL[0].contains(".m4s")) {
                ps_ptr<char> init;
                for (auto& entry : m_playlistContent) {
                    if (entry.starts_with("#EXT-X-KEY:")) { stopSong(); return {}; }
                    if (!entry.starts_with("#EXT-X-MAP:")) continue;
                    const char* start = strstr(entry.c_get(), "URI=\\\"");
                    if (!start || init.valid() || entry.contains("BYTERANGE=")) { stopSong(); return {}; }
                    start += 5;
                    const char* end = strchr(start, '"');
                    char ref[256] = {};
                    if (!end || end <= start || size_t(end - start) >= sizeof(ref)) { stopSong(); return {}; }
                    memcpy(ref, start, end - start);
                    const auto url = SimpleRadioHls::resolve(m_m3u8_host.get(), ref);
                    if (!url.valid) { stopSong(); return {}; }
                    init.clone_from(url.text);
                }
                if (!init.valid()) { stopSong(); return {}; }
                SimpleRadioFlac::stream.loading = true;
                while (m_linesWithURL.size() > 3) m_linesWithURL.pop_front();
                vector_clear_and_shrink(m_playlistContent);
                return init;
            }''')]),
    'void Audio::processWebStreamHLS(': (
        '2a0571f1ce34f96aa3a2ba8a354c83206555b96535b8ceaada9a1f29cebc1e00',
        [('void Audio::processWebStreamHLS() {',
          'void Audio::processWebStreamHLS() {\n#include "hls_flac_pump.inc"')]),
}


def reviewed_blocks():
    for key in dict.fromkeys([*PATCHES, *EXTRA]):
        digest, blocks = EXTRA.get(key, (None, []))
        if key in PATCHES:
            digest, base = PATCHES[key]
            blocks = [base, *blocks]
        yield key, digest, blocks


def patch_source(source):
    source = source.replace('\r\n', '\n')
    modified = False
    for signature, expected_hash, blocks in reviewed_blocks():
        matches = list(re.finditer(r'(?ms)^' + re.escape(signature) + r'.*?^}', source))
        if len(matches) != 1:
            raise RuntimeError('Audio network fix: missing/duplicate ' + signature)
        match = matches[0]
        function = match.group()
        original = function
        for old, new in reversed(blocks):
            original = original.replace(new, old)
        if hashlib.sha256(original.encode()).hexdigest() != expected_hash:
            raise RuntimeError('Audio network fix: unfamiliar pinned source: ' + signature)
        patched = original
        for old, new in blocks:
            if patched.count(old) != 1:
                raise RuntimeError('Audio network fix: unexpected block: ' + signature)
            patched = patched.replace(old, new)
        if patched != function:
            source = source[:match.start()] + patched + source[match.end():]
            modified = True
    if INCLUDE not in source:
        if not modified or source.count('#include "Audio.h"\n') != 1:
            raise RuntimeError('Audio network fix: missing include')
        source = source.replace('#include "Audio.h"\n', '#include "Audio.h"\n' + INCLUDE, 1)
    if source.count(INCLUDE) != 1:
        raise RuntimeError('Audio network fix: duplicate include')
    return source


def apply_patch_to_dependency(env):
    env.AppendUnique(LINKFLAGS=['-Wl,--wrap=tcp_recved', '-Wl,--wrap=sys_mbox_new'])
    root = Path(env.subst('$PROJECT_DIR'))
    source_dir = Path(env.subst('$PROJECT_LIBDEPS_DIR')) / env.subst('$PIOENV') / 'ESP32-audioI2S' / 'src'
    audio = source_dir / 'Audio.cpp'
    original = audio.read_text(encoding='utf-8')
    patched = patch_source(original)
    for name in ('audio_network_control.h', 'hls_flac.h', 'hls_flac_pump.inc'):
        header = root / 'src/audio' / name
        target = source_dir / ('SimpleRadioAudioNetwork.h' if name == 'audio_network_control.h' else name)
        if not target.is_file() or target.read_bytes() != header.read_bytes():
            shutil.copyfile(header, target)
    if patched != original:
        audio.write_text(patched, encoding='utf-8', newline='\n')
    print('SimpleRadio audio: bounded connection and cooperative headers verified')


if 'Import' in globals():
    Import('env')
    if not env.IsIntegrationDump() and 'clean' not in globals().get('COMMAND_LINE_TARGETS', []):
        apply_patch_to_dependency(env)

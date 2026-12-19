// Included from Audio::processWebStreamHLS in the pinned audio library.
// Keep a single FLAC decoder (and its ring buffer) across HTTP responses.
if (SimpleRadioFlac::stream.loading || SimpleRadioFlac::stream.ready) {
    auto& hls = SimpleRadioFlac::stream;
    auto& scratch = m_pwsHLS.ID3Buff;
    if (m_f_firstCall) {
        m_f_firstCall = false;
        SimpleRadioAudio::selectFlacSocket(m_client->localPort(), m_client->remotePort());
        m_f_m3u8data = true;
        m_audioFilePosition = 0;
        m_controlCounter = 100;
        hls.received = 0;
        hls.fragment = {};
        if (m_f_chunked || !m_audioFileSize || m_codec != CODEC_FLAC ||
            (hls.loading && m_audioFileSize > SimpleRadioFlac::MAX_INIT)) {
            AUDIO_LOG_WARN("Unsupported HLS FLAC response");
            stopSong();
            return;
        }
        if (hls.loading) {
            scratch.alloc(std::max<size_t>(m_audioFileSize, SimpleRadioFlac::MAX_TAG), "HLS FLAC init/ID3");
            if (!scratch.get()) { stopSong(); return; }
        }
    }

    const int available = m_client->available();
    if (available <= 0) {
        if (!m_client->connected()) stopSong();
        return;
    }
    size_t count = std::min<size_t>(available, m_audioFileSize - hls.received);
    if (!hls.loading) count = std::min(count, InBuff.writeSpace());
    if (!count) return;
    auto* buf = hls.loading ? scratch.get() + hls.received : InBuff.getWritePtr();
    const int n = audioFileRead(buf, count);
    if (n <= 0) return; // the application also watches for stalled playback
    hls.received += n;
    if (hls.loading) {
        if (hls.received < m_audioFileSize) return;
        SimpleRadioFlac::Format format;
        if (!format.parse({scratch.get(), hls.received})) {
            AUDIO_LOG_WARN("Expected a single FLAC audio track in HLS init");
            stopSong();
            return;
        }
        if (!initializeDecoder()) return;
        m_decoder->setRawBlockParams(format.channels, format.rate, format.bits, 0, 0);
        hls.loading = false;
        hls.ready = true;
        m_f_continue = true;
        return;
    }

    size_t written = 0;
    const bool first = !hls.fragment.media;
    if (!hls.fragment.consume(buf, n, written, scratch.get())) { stopSong(); return; }
    if (written) InBuff.bytesWritten(written);
    if (first && hls.fragment.media && hls.fragment.tagBytes) {
        SimpleRadioFlac::Title tag;
        if (tag.parse(scratch.get(), hls.fragment.tagBytes)) {
            info(*this, evt_streamtitle, "{} - {}", tag.artist, tag.title);
        }
    }
    if (!m_f_stream && InBuff.bufferFilled() > 3 * settings.BUFFER_TRESHOLD_HLS) m_f_stream = true;
    if (hls.received == m_audioFileSize) {
        if (!hls.fragment.complete()) { stopSong(); return; }
        m_f_continue = true;
    }
    return;
}

// [movies] intro_music=<file> (30 Dec 2026): the 2001 intro music from the player's own Audio\Music\Intro\intro.sad,
// played beside a silent intro film. The public package ships no original sound.
//
// The .sad is a "LiOnHeAd" file: named sections (32 byte name, uint32 size). "LHAudioWaveData" is one MPEG audio
// Layer II stream (22050 Hz stereo, 128 kbit/s). Windows' own decoder turns it into 16-bit PCM in memory. Anything
// unexpected in the file, or no decoder: no music, and the film plays silently.
//
// The level and fades are the ones the film was finished with (encode.py): gain 1.38, 0.12 s in, 2.5 s out at 64.208 s.
namespace intro_music {
constexpr double kGain = 1.38, kFadeIn = .12, kFadeOutAt = 64.208333, kFadeOut = 2.5, kLength = 3202000.0 / 48000.0;

struct Pcm { std::vector<short> samples; DWORD rate = 0; WORD channels = 0; };

// The wave section of a LiOnHeAd bank; false for any other file.
bool ReadStream(const wchar_t* path, std::vector<BYTE>& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return false;
    std::vector<BYTE> d;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    bool ok = size > 64 && size < 64 * 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0;
    if (ok) { d.resize(size_t(size)); ok = fread(d.data(), 1, d.size(), f) == d.size(); }
    fclose(f);
    if (!ok || memcmp(d.data(), "LiOnHeAd", 8) != 0) return false;
    for (size_t at = 8; at + 36 <= d.size();) {
        DWORD n = 0; memcpy(&n, &d[at + 32], 4);
        if (n > d.size() - at - 36) return false;
        if (strncmp(reinterpret_cast<const char*>(&d[at]), "LHAudioWaveData", 32) == 0) {
            out.assign(d.begin() + at + 36, d.begin() + at + 36 + n);
            return out.size() > 4;
        }
        at += 36 + n;
    }
    return false;
}

struct Frame { DWORD bytes = 0, rate = 0, samples = 0, kbps = 0; WORD channels = 0; };
bool ReadFrame(const BYTE* p, size_t left, Frame& out) {   // an MPEG-1 or MPEG-2 Layer II header
    if (left < 4 || p[0] != 0xff || (p[1] & 0xe0) != 0xe0) return false;
    const int version = (p[1] >> 3) & 3, layer = (p[1] >> 1) & 3, rateAt = p[2] >> 4, hzAt = (p[2] >> 2) & 3;
    if ((version != 3 && version != 2) || layer != 2 || rateAt == 0 || rateAt == 15 || hzAt == 3) return false;
    static const WORD kbps1[15] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384};
    static const WORD kbps2[15] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    static const DWORD hz[3] = {44100, 48000, 32000};
    out.rate = version == 3 ? hz[hzAt] : hz[hzAt] / 2;
    out.kbps = version == 3 ? kbps1[rateAt] : kbps2[rateAt];
    out.samples = 1152;
    out.channels = (p[3] >> 6) == 3 ? 1 : 2;
    out.bytes = 144000 * out.kbps / out.rate + ((p[2] >> 1) & 1);
    return out.bytes > 4 && out.bytes <= left;
}

bool Decode(const std::vector<BYTE>& mpeg, double seconds, Pcm& out, HRESULT& hr) {
    hr = E_FAIL;
    size_t at = 0; Frame first;
    while (at + 4 < mpeg.size() && !ReadFrame(&mpeg[at], mpeg.size() - at, first)) ++at;
    if (!first.bytes) return false;
    IMFTransform* mft = nullptr; IMFMediaType* in = nullptr; IMFMediaType* pcm = nullptr;
    hr = CoCreateInstance(CLSID_CMSMPEGAudDecMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft));
    MPEG1WAVEFORMAT wave = {};
    wave.wfx.wFormatTag = WAVE_FORMAT_MPEG; wave.wfx.nChannels = first.channels; wave.wfx.nSamplesPerSec = first.rate;
    wave.wfx.nAvgBytesPerSec = first.kbps * 125; wave.wfx.nBlockAlign = WORD(first.bytes);
    wave.wfx.cbSize = sizeof(wave) - sizeof(WAVEFORMATEX);
    wave.fwHeadLayer = ACM_MPEG_LAYER2; wave.dwHeadBitrate = first.kbps * 1000;
    wave.fwHeadMode = first.channels == 1 ? ACM_MPEG_SINGLECHANNEL : ACM_MPEG_STEREO; wave.fwHeadModeExt = 1; wave.wHeadEmphasis = 1;
    wave.fwHeadFlags = first.rate >= 32000 ? ACM_MPEG_ID_MPEG1 : 0;
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&in);
    if (SUCCEEDED(hr)) hr = MFInitMediaTypeFromWaveFormatEx(in, &wave.wfx, sizeof(wave));
    if (SUCCEEDED(hr)) hr = mft->SetInputType(0, in, 0);
    for (DWORD i = 0; SUCCEEDED(hr) && !pcm; ++i) {
        IMFMediaType* t = nullptr; GUID sub = {}; UINT32 bits = 0;
        hr = mft->GetOutputAvailableType(0, i, &t);
        if (FAILED(hr)) break;
        if (SUCCEEDED(t->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == MFAudioFormat_PCM &&
            SUCCEEDED(t->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) && bits == 16) pcm = t;
        else t->Release();
    }
    UINT32 rate = 0, channels = 0;
    if (SUCCEEDED(hr)) hr = mft->SetOutputType(0, pcm, 0);
    if (SUCCEEDED(hr)) hr = pcm->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    if (SUCCEEDED(hr)) hr = pcm->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    if (SUCCEEDED(hr) && (channels < 1 || channels > 2 || rate < 8000 || rate > 96000)) hr = E_UNEXPECTED;
    MFT_OUTPUT_STREAM_INFO info = {};
    if (SUCCEEDED(hr)) hr = mft->GetOutputStreamInfo(0, &info);
    if (SUCCEEDED(hr)) mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    out.rate = rate; out.channels = WORD(channels);
    const size_t want = size_t(seconds * rate + .5) * channels;
    IMFMediaBuffer* outBuffer = nullptr; IMFSample* outSample = nullptr;
    if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer((std::max)(info.cbSize, DWORD(65536)), &outBuffer);
    if (SUCCEEDED(hr)) hr = MFCreateSample(&outSample);
    if (SUCCEEDED(hr)) hr = outSample->AddBuffer(outBuffer);
    LONGLONG time = 0;
    for (bool drained = false; SUCCEEDED(hr) && out.samples.size() < want;) {
        MFT_OUTPUT_DATA_BUFFER o = {}; o.pSample = outSample; DWORD status = 0;
        outBuffer->SetCurrentLength(0);
        const HRESULT got = mft->ProcessOutput(0, 1, &o, &status);
        if (o.pEvents) o.pEvents->Release();
        if (got == S_OK) {
            BYTE* p = nullptr; DWORD n = 0;
            if (SUCCEEDED(outBuffer->Lock(&p, nullptr, &n))) {
                const size_t old = out.samples.size(); out.samples.resize(old + n / 2); memcpy(&out.samples[old], p, n / 2 * 2);
                outBuffer->Unlock();
            }
            continue;
        }
        if (got != MF_E_TRANSFORM_NEED_MORE_INPUT) { hr = got; break; }
        if (drained) break;
        Frame f;
        while (at + 4 < mpeg.size() && !ReadFrame(&mpeg[at], mpeg.size() - at, f)) ++at;   // resynchronise after a cut frame
        if (!f.bytes || at + 4 >= mpeg.size()) { mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); drained = true; continue; }
        IMFMediaBuffer* b = nullptr; IMFSample* s = nullptr; BYTE* p = nullptr;
        hr = MFCreateMemoryBuffer(f.bytes, &b);
        if (SUCCEEDED(hr) && SUCCEEDED(hr = b->Lock(&p, nullptr, nullptr))) { memcpy(p, &mpeg[at], f.bytes); b->Unlock(); b->SetCurrentLength(f.bytes); }
        if (SUCCEEDED(hr)) hr = MFCreateSample(&s);
        if (SUCCEEDED(hr)) { s->AddBuffer(b); s->SetSampleTime(time); hr = mft->ProcessInput(0, s, 0); }
        time += LONGLONG(f.samples) * 10000000 / f.rate; at += f.bytes;
        if (s) s->Release();
        if (b) b->Release();
    }
    if (outSample) outSample->Release();
    if (outBuffer) outBuffer->Release();
    if (pcm) pcm->Release();
    if (in) in->Release();
    if (mft) mft->Release();
    if (out.samples.size() > want) out.samples.resize(want);
    return SUCCEEDED(hr) && out.samples.size() >= rate * channels;   // at least a second of sound
}

void Shape(Pcm& pcm) {
    for (size_t i = 0; i < pcm.samples.size(); ++i) {
        const double t = double(i / pcm.channels) / pcm.rate;
        double g = kGain * (std::min)(1.0, t / kFadeIn);
        if (t > kFadeOutAt) g *= .5 * (1.0 + cos(3.14159265358979 * (std::min)(1.0, (t - kFadeOutAt) / kFadeOut)));
        pcm.samples[i] = short((std::max)(-32768.0, (std::min)(32767.0, pcm.samples[i] * g)));
    }
}

class Player {
    Pcm pcm; HWAVEOUT out = nullptr; WAVEHDR head = {}; bool playing = false; DWORD base = 0;
public:
    HRESULT decoded = S_FALSE;
    MMRESULT opened = MMSYSERR_NODRIVER;
    bool Load(const wchar_t* path) {
        std::vector<BYTE> mpeg;
        if (!ReadStream(path, mpeg) || !Decode(mpeg, kLength, pcm, decoded)) return false;
        Shape(pcm);
        WAVEFORMATEX f = {}; f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = pcm.channels; f.nSamplesPerSec = pcm.rate; f.wBitsPerSample = 16;
        f.nBlockAlign = WORD(pcm.channels * 2); f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
        opened = waveOutOpen(&out, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
        if (opened != MMSYSERR_NOERROR) { out = nullptr; return false; }
        return true;
    }
    size_t Milliseconds() const { return pcm.rate ? pcm.samples.size() / pcm.channels * 1000 / pcm.rate : 0; }
    // Start (or restart) so that the sound matches a film time in seconds.
    void PlayFrom(double seconds) {
        if (!out) return;
        waveOutReset(out);
        if (head.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &head, sizeof(head));
        const size_t skip = size_t((std::max)(0.0, seconds) * pcm.rate) * pcm.channels;
        playing = false;
        if (skip >= pcm.samples.size()) return;
        head = {}; head.lpData = reinterpret_cast<LPSTR>(&pcm.samples[skip]); head.dwBufferLength = DWORD((pcm.samples.size() - skip) * 2);
        base = DWORD(skip / pcm.channels);
        playing = waveOutPrepareHeader(out, &head, sizeof(head)) == MMSYSERR_NOERROR && waveOutWrite(out, &head, sizeof(head)) == MMSYSERR_NOERROR;
    }
    // Seconds into the film that the sound has reached; negative when it is not playing.
    double Position() const {
        if (!playing || (head.dwFlags & WHDR_DONE)) return -1.0;
        MMTIME t = {}; t.wType = TIME_SAMPLES;
        if (waveOutGetPosition(out, &t, sizeof(t)) != MMSYSERR_NOERROR || t.wType != TIME_SAMPLES) return -1.0;
        return double(base + t.u.sample) / pcm.rate;
    }
    ~Player() {
        if (!out) return;
        waveOutReset(out);
        if (head.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &head, sizeof(head));
        waveOutClose(out);
    }
};
} // namespace intro_music

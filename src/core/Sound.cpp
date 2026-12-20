#include "Sound.hpp"
#include "Guard.hpp"
#include "Log.hpp"
#include "Paths.hpp"
#include "SoundFile.hpp"
#include "Synth.hpp"

#include <windows.h>
#include <mmsystem.h>
#include <xaudio2.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

namespace sound {

namespace {

constexpr int rate = synth::rate;

using Clip = std::vector<int16_t>;
using ClipRef = std::shared_ptr<const Clip>;

enum class Kind { play, prepare, scan };

struct Job {
    Kind kind;
    std::string sound;
    float volume = 1.f;
    float pitch = 1.f;
};

constexpr size_t maxJobs = 16;
constexpr size_t maxFiles = 64;
constexpr size_t maxCachedFiles = 16;
constexpr int voiceCount = 12;
// the engine stops mixing this long after the last sound, the output closes after `closeAfter` unless held
constexpr ULONGLONG engineRest = 4000;
constexpr ULONGLONG closeAfter = 20000;
constexpr ULONGLONG reopenWait = 10000;

std::mutex lock;
std::deque<Job> jobs;
bool quit = false;
HANDLE wake = nullptr;
// a plain thread handle: a std::thread still joinable when the game exits without unloading Facet would end the
// game in std::terminate from its destructor
HANDLE worker = nullptr;

std::mutex listLock;
std::vector<std::string> fileList;
std::map<std::string, std::string, std::less<>> problems;

std::atomic<bool> lost{false};

struct Callback final : IXAudio2EngineCallback {
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override { lost.store(true, std::memory_order_relaxed); }
};

using CreateFn = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);

struct Voice {
    IXAudio2SourceVoice* source = nullptr;
    ClipRef clip;
    ULONGLONG started = 0;
};

// Everything from here on is only touched by the sound thread.
struct XAudio {
    HMODULE dll = nullptr;
    IXAudio2* engine = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    Callback callback;
    Voice voices[voiceCount];
    bool running = false;
    ULONGLONG busyAt = 0;
    ULONGLONG failedAt = 0;
} xa;

// waveOut, when XAudio2 can't open: one sound at a time, volume and pitch baked into the samples
struct WaveOut {
    HWAVEOUT out = nullptr;
    WAVEHDR header{};
    Clip buffer;
} wo;

ULONGLONG lastPlay = 0;
bool loggedOutput = false;
bool loggedNoOutput = false;

struct Cached {
    ClipRef clip;
    uintmax_t size = 0;
    std::filesystem::file_time_type time{};
    ULONGLONG used = 0;
};
std::map<std::string, Cached, std::less<>> cache;

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

// only a plain file name inside the sounds folder, whatever the config says
bool safeName(std::string_view name) {
    return name.size() >= 5 && name.size() <= 120 && name.find_first_of("/\\:") == std::string_view::npos &&
           name.find("..") == std::string_view::npos && soundfile::supported(name);
}

void closeXAudio() {
    for (auto& v : xa.voices) {
        if (v.source) v.source->DestroyVoice();
        v = Voice{};
    }
    if (xa.master) xa.master->DestroyVoice();
    xa.master = nullptr;
    if (xa.engine) {
        xa.engine->UnregisterForCallbacks(&xa.callback);
        xa.engine->Release();
    }
    xa.engine = nullptr;
    if (xa.dll) FreeLibrary(xa.dll);
    xa.dll = nullptr;
    xa.running = false;
}

bool openXAudio() {
    if (xa.engine) return true;
    const ULONGLONG now = GetTickCount64();
    if (xa.failedAt == ~0ull || (xa.failedAt && now - xa.failedAt < reopenWait)) return false;
    lost.store(false, std::memory_order_relaxed);
    HRESULT hr = E_FAIL;
    xa.dll = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto create = xa.dll ? reinterpret_cast<CreateFn>(GetProcAddress(xa.dll, "XAudio2Create")) : nullptr;
    // processor 0 is XAUDIO2_USE_DEFAULT_PROCESSOR in 2.9
    // Wine 9's xaudio2 (FAudio) reads a null pointer in CreateMasteringVoice when there is no sound device at all; a
    // fault here leaves the engine as it is and the rest of the session plays through waveOut
    bool clean = guard::call("xaudio2 open", [&] {
        if (create) hr = create(&xa.engine, 0, static_cast<XAUDIO2_PROCESSOR>(0));
        if (SUCCEEDED(hr)) {
            xa.engine->RegisterForCallbacks(&xa.callback);
            hr = xa.engine->CreateMasteringVoice(&xa.master);
        }
    });
    if (!clean) {
        // the dll stays loaded: an engine that faulted halfway may still run threads in it
        xa = {};
        xa.failedAt = ~0ull;
        logger::warn("sound: xaudio2 faulted while opening, playing through waveOut");
        return false;
    }
    if (FAILED(hr)) {
        closeXAudio();
        if (!xa.failedAt) logger::info("sound: xaudio2 could not open (0x{:08X}), playing through waveOut", unsigned(hr));
        xa.failedAt = now;
        return false;
    }
    xa.failedAt = 0;
    xa.running = true;
    xa.busyAt = now;
    if (!loggedOutput) logger::info("sound: playing through xaudio2");
    loggedOutput = true;
    return true;
}

bool busy(Voice& v) {
    if (!v.source) return false;
    XAUDIO2_VOICE_STATE state{};
    v.source->GetState(&state);
    if (state.BuffersQueued) return true;
    v.clip.reset();
    return false;
}

Voice* freeVoice() {
    Voice* empty = nullptr;
    for (auto& v : xa.voices) {
        if (!v.source) {
            if (!empty) empty = &v;
            continue;
        }
        if (!busy(v)) return &v;
    }
    Voice* pick = empty;
    if (!pick) {
        // every voice plays: the one that started first makes room
        pick = &xa.voices[0];
        for (auto& v : xa.voices)
            if (v.started < pick->started) pick = &v;
        pick->source->DestroyVoice();
        *pick = Voice{};
    }
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 1;
    f.nSamplesPerSec = rate;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 2;
    f.nAvgBytesPerSec = rate * 2;
    if (FAILED(xa.engine->CreateSourceVoice(&pick->source, &f, 0, 4.f))) pick->source = nullptr;
    return pick->source ? pick : nullptr;
}

bool playXAudio(const ClipRef& clip, float volume, float pitch) {
    if (lost.load(std::memory_order_relaxed)) {
        logger::info("sound: the output device went away, opening the new one");
        closeXAudio();
        if (xa.failedAt != ~0ull) xa.failedAt = 0;
    }
    if (!openXAudio()) return false;
    Voice* v = freeVoice();
    if (!v) return false;
    if (!xa.running && SUCCEEDED(xa.engine->StartEngine())) xa.running = true;
    XAUDIO2_BUFFER buffer{};
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    buffer.AudioBytes = UINT32(clip->size() * sizeof(int16_t));
    buffer.pAudioData = reinterpret_cast<const BYTE*>(clip->data());
    v->source->SetVolume(volume);
    v->source->SetFrequencyRatio(pitch);
    // the voice keeps the clip from before XAudio2 can read it; one whose buffer went in but did not start is
    // taken down, so nothing is left reading a clip it no longer holds
    v->clip = clip;
    if (FAILED(v->source->SubmitSourceBuffer(&buffer))) {
        v->clip.reset();
        return false;
    }
    if (FAILED(v->source->Start(0))) {
        v->source->DestroyVoice();
        *v = Voice{};
        return false;
    }
    v->started = xa.busyAt = GetTickCount64();
    return true;
}

void haltWaveOut() {
    if (!wo.out) return;
    waveOutReset(wo.out);
    if (wo.header.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo.out, &wo.header, sizeof(wo.header));
    wo.header = {};
}

void closeWaveOut() {
    if (!wo.out) return;
    haltWaveOut();
    waveOutClose(wo.out);
    wo.out = nullptr;
}

bool openWaveOut() {
    if (wo.out) return true;
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 1;
    f.nSamplesPerSec = rate;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 2;
    f.nAvgBytesPerSec = rate * 2;
    MMRESULT r = waveOutOpen(&wo.out, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r == MMSYSERR_NOERROR) return true;
    wo.out = nullptr;
    if (!loggedNoOutput) logger::warn("sound: no output to play on ({})", unsigned(r));
    loggedNoOutput = true;
    return false;
}

// scaled here, not with waveOutSetVolume, which would change the game's own volume as well
void playWaveOut(const Clip& clip, float volume, float pitch) {
    if (!openWaveOut()) return;
    haltWaveOut();
    const size_t count = std::max<size_t>(1, size_t(double(clip.size()) / pitch));
    wo.buffer.resize(count);
    for (size_t i = 0; i < count; i++) {
        double at = double(i) * pitch;
        size_t j = std::min(size_t(at), clip.size() - 1), k = std::min(j + 1, clip.size() - 1);
        float s = float(clip[j]) + float(clip[k] - clip[j]) * float(at - double(j));
        wo.buffer[i] = int16_t(std::lround(std::clamp(s * volume, -32768.f, 32767.f)));
    }
    wo.header.lpData = reinterpret_cast<LPSTR>(wo.buffer.data());
    wo.header.dwBufferLength = DWORD(wo.buffer.size() * sizeof(int16_t));
    if (waveOutPrepareHeader(wo.out, &wo.header, sizeof(wo.header)) != MMSYSERR_NOERROR) {
        wo.header = {};
        return;
    }
    if (waveOutWrite(wo.out, &wo.header, sizeof(wo.header)) != MMSYSERR_NOERROR) haltWaveOut();
}

ClipRef toClip(const std::vector<float>& v) {
    auto clip = std::make_shared<Clip>(v.size());
    for (size_t i = 0; i < v.size(); i++) (*clip)[i] = int16_t(std::lround(std::clamp(v[i], -1.f, 1.f) * 32767.f));
    return clip;
}

void setProblem(std::string_view name, std::string reason) {
    std::lock_guard g(listLock);
    if (!reason.empty()) problems[std::string(name)] = std::move(reason);
    else if (auto it = problems.find(name); it != problems.end()) problems.erase(it);
}

// the file is read again when its size or time changed, so a sound swapped in the folder plays the new one
ClipRef loadFile(std::string_view name) {
    if (!safeName(name)) return nullptr;
    const auto path = folder() / logger::widen(name);
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        setProblem(name, "The file is not in the sounds folder any more");
        return nullptr;
    }
    const auto time = std::filesystem::last_write_time(path, ec);
    auto it = cache.find(name);
    if (it != cache.end() && it->second.size == size && it->second.time == time) return it->second.clip;
    if (size > soundfile::maxBytes) {
        setProblem(name, "Larger than 16 MB");
        return nullptr;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream in(path, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) {
        setProblem(name, "The file could not be opened");
        return nullptr;
    }
    std::string error;
    std::vector<float> samples;
    guard::Untimed untimed;
    if (!guard::call("sound file", [&] { samples = soundfile::decode(bytes, name, rate, error); })) error = "The file could not be read";
    if (samples.empty()) {
        if (error.empty()) error = "The file holds no sound";
        logger::info("sound: a file in the sounds folder could not be read: {}", error);
        setProblem(name, error);
        return nullptr;
    }
    setProblem(name, {});
    size_t files = 0;
    for (auto& [key, c] : cache) files += c.size ? 1 : 0;
    while (files >= maxCachedFiles) {
        auto oldest = cache.end();
        for (auto c = cache.begin(); c != cache.end(); ++c)
            if (c->second.size && (oldest == cache.end() || c->second.used < oldest->second.used)) oldest = c;
        cache.erase(oldest);
        files--;
    }
    auto clip = toClip(samples);
    cache[std::string(name)] = Cached{clip, size, time, GetTickCount64()};
    return clip;
}

ClipRef clipOf(std::string_view sound) {
    if (isFile(sound)) return loadFile(sound);
    if (auto it = cache.find(sound); it != cache.end()) return it->second.clip;
    std::vector<float> samples;
    guard::Untimed untimed;
    guard::call("sound make", [&] { samples = synth::make(sound); });
    if (samples.empty()) return nullptr;
    auto clip = toClip(samples);
    cache[std::string(sound)] = Cached{clip, 0, {}, GetTickCount64()};
    return clip;
}

void scan() {
    std::vector<std::string> found;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(folder(), ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::string name = logger::narrow(it->path().filename().wstring());
        if (!safeName(name) || !it->is_regular_file(ec)) continue;
        found.push_back(std::move(name));
        if (found.size() >= maxFiles) break;
    }
    std::sort(found.begin(), found.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    std::lock_guard g(listLock);
    fileList = std::move(found);
}

void handle(const Job& job) {
    if (job.kind == Kind::scan) {
        scan();
        return;
    }
    ClipRef clip = clipOf(job.sound);
    if (!clip || clip->empty()) return;
    const ULONGLONG now = GetTickCount64();
    if (auto it = cache.find(job.sound); it != cache.end()) it->second.used = now;
    lastPlay = now;
    if (job.kind == Kind::prepare) {
        if (!openXAudio()) openWaveOut();
        return;
    }
    const float volume = std::clamp(job.volume, 0.f, 1.f), pitch = std::clamp(job.pitch, 0.25f, 4.f);
    if (!playXAudio(clip, volume, pitch)) playWaveOut(*clip, volume, pitch);
}

void rest() {
    const ULONGLONG now = GetTickCount64();
    if (xa.engine && xa.running) {
        bool any = false;
        for (auto& v : xa.voices) any = busy(v) || any;
        if (any) xa.busyAt = now;
        else if (now - xa.busyAt > engineRest) {
            xa.engine->StopEngine();
            xa.running = false;
        }
    }
    if (now - lastPlay < closeAfter) return;
    if (xa.engine && !xa.running) closeXAudio();
    // a clip is at most a few seconds long, so this long after the last one the device has nothing left to play
    closeWaveOut();
}

DWORD WINAPI run(void*) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        const bool open = xa.engine || wo.out;
        WaitForSingleObject(wake, xa.running ? 250 : open ? 5000 : INFINITE);
        std::deque<Job> todo;
        {
            std::scoped_lock g(lock);
            if (quit) break;
            todo.swap(jobs);
        }
        for (const auto& job : todo) handle(job);
        rest();
    }
    closeXAudio();
    closeWaveOut();
    cache.clear();
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

void push(Job job) {
    std::scoped_lock g(lock);
    if (quit) return;
    if (!wake) {
        wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake) return;
        worker = CreateThread(nullptr, 0, run, nullptr, 0, nullptr);
        if (!worker) {
            CloseHandle(wake);
            wake = nullptr;
            return;
        }
    }
    if (jobs.size() >= maxJobs) jobs.pop_front();
    jobs.push_back(std::move(job));
    SetEvent(wake);
}

}

bool isFile(std::string_view sound) { return safeName(sound); }

void play(std::string_view sound, float volume, float pitch) {
    if (sound.empty() || volume <= 0.f) return;
    push({Kind::play, std::string(sound), volume, pitch});
}

void prepare(std::string_view sound) {
    if (!sound.empty()) push({Kind::prepare, std::string(sound)});
}

bool stop() {
    {
        std::scoped_lock g(lock);
        quit = true;
        jobs.clear();
        if (wake) SetEvent(wake);
    }
    if (worker) {
        if (WaitForSingleObject(worker, 3000) != WAIT_OBJECT_0) {
            logger::warn("sound: the sound thread did not stop in time");
            return false;
        }
        CloseHandle(worker);
        worker = nullptr;
    }
    if (wake) CloseHandle(wake);
    wake = nullptr;
    return true;
}

std::filesystem::path folder() { return paths::root() / L"sounds"; }

void openFolder() { paths::show(folder()); }

void rescan() { push({Kind::scan, {}}); }

std::vector<std::string> files() {
    std::lock_guard g(listLock);
    return fileList;
}

std::string problem(std::string_view name) {
    std::lock_guard g(listLock);
    auto it = problems.find(name);
    return it == problems.end() ? std::string() : it->second;
}

}

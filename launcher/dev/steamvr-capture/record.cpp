// Public compositor mirrors only: never capture the desktop or inject input.
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <codecapi.h>
#include <wrl/client.h>
#include <openvr.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <Xinput.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <timeapi.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>
#include <memory>
#include "slow_game.hpp"
#include "card_picture.hpp"
#include "test_pictures.hpp"
using Microsoft::WRL::ComPtr;
using Json=nlohmann::json;
static void check(HRESULT value) { if (FAILED(value)) throw std::runtime_error("HRESULT "+std::to_string(value)); }
static int64_t utc() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
static bool steamvr_running() {
    const auto snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if (snap==INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W p{sizeof(p)}; bool found=false;
    if (Process32FirstW(snap,&p)) do { if (_wcsicmp(p.szExeFile,L"vrserver.exe")==0) found=true; } while (Process32NextW(snap,&p));
    CloseHandle(snap); return found;
}
// A picture on its way to the encoder: still on the graphics card, or (the older path) as bytes in main memory.
struct Picture {
    CardPicture::Held on_card; std::vector<BYTE> bytes;
};
struct Encoder {
    ComPtr<IMFSinkWriter> writer; DWORD stream{},sound{}; UINT w{},h{}; bool has_sound{};
    std::unique_ptr<CardPicture> card;  // set: pictures stay on the graphics card (card_picture.hpp)
    // On the card the video's even places (one per 1/rate s) are filled here; on the older path Media Foundation does it.
    // Editors expect even frame times. A picture takes the place nearest to its time and stays until the next one; the
    // first one also fills what came before it.
    CardPicture::Held held; bool held_shown{}; LONGLONG place{}; UINT rate{}; uint64_t repeated{},skipped{};
    std::function<void()> alive;  // told at every place filled: catching up after a late start can take a while
    DWORD patience_ms{100};  // how long a repeated picture may wait for a free texture; the tests feed faster than real time
    std::mutex lock;  // the sound thread writes beside the picture loop
    // The newest picture waits until the next one's place is known: in a fragmented MP4 only the lengths of the pictures
    // place them. Pictures left out while the card was too busy used to be cut out of the video that way, and the picture
    // ran ahead of the sound: by 8.4 s in a part of 1 Jan 2027.
    CardPicture::Held last; LONGLONG last_place{};
    // high: H.264 High profile. sound_rate (44100 or 48000): adds a stereo AAC track fed by add_sound.
    // on_card: the device the pictures are drawn with (CardPicture::make_device); without it they come as bytes.
    void open(const std::filesystem::path& path,UINT width,UINT height,UINT fps,UINT bitrate=16000000,bool high=false,UINT sound_rate=0,
              ID3D11Device* on_card=nullptr) {
        w=width; h=height; release(); place=0; rate=fps; repeated=skipped=0;
        ComPtr<IMFAttributes> attrs; check(MFCreateAttributes(&attrs,4));
        if (on_card) {
            card=std::make_unique<CardPicture>(); card->open(on_card,w,h); card->finished=[this] { return encoded(); };
            check(attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER,card->manager.Get()));
        }
        check(attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,TRUE));
        // Fragmented MP4 (19 Oct 2026): what was written stays playable if this process dies before Finalize.
        // SteamVR quitting after the headset dropped out ended a recorder mid-part and left an mdat with no index.
        check(attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE,MFTranscodeContainerType_FMPEG4));
        // A stream that runs ahead must not stall the other one; both arrive in real time anyway.
        check(attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING,TRUE));
        check(MFCreateSinkWriterFromURL(path.c_str(),nullptr,attrs.Get(),&writer));
        ComPtr<IMFMediaType> out,in; check(MFCreateMediaType(&out));
        check(out->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)); check(out->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_H264));
        check(out->SetUINT32(MF_MT_AVG_BITRATE,bitrate));
        if (high) check(out->SetUINT32(MF_MT_MPEG2_PROFILE,eAVEncH264VProfile_High)); check(out->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
        check(MFSetAttributeSize(out.Get(),MF_MT_FRAME_SIZE,w,h)); check(MFSetAttributeRatio(out.Get(),MF_MT_FRAME_RATE,fps,1));
        check(MFSetAttributeRatio(out.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1)); check(writer->AddStream(out.Get(),&stream));
        check(MFCreateMediaType(&in)); check(in->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
        check(in->SetGUID(MF_MT_SUBTYPE,card?MFVideoFormat_NV12:MFVideoFormat_RGB32)); check(in->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
        check(MFSetAttributeSize(in.Get(),MF_MT_FRAME_SIZE,w,h)); check(MFSetAttributeRatio(in.Get(),MF_MT_FRAME_RATE,fps,1));
        check(MFSetAttributeRatio(in.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1));
        if (!card) check(in->SetUINT32(MF_MT_DEFAULT_STRIDE,w*4));
        check(writer->SetInputMediaType(stream,in.Get(),nullptr));
        if (sound_rate) {
            // 192 kbit/s AAC-LC; the Windows AAC encoder takes 16-bit PCM at 44.1 or 48 kHz.
            ComPtr<IMFMediaType> aac,pcm; check(MFCreateMediaType(&aac));
            check(aac->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio)); check(aac->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_AAC));
            check(aac->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16)); check(aac->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,sound_rate));
            check(aac->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2)); check(aac->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,24000));
            check(writer->AddStream(aac.Get(),&sound));
            check(MFCreateMediaType(&pcm));
            check(pcm->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio)); check(pcm->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_PCM));
            check(pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16)); check(pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,sound_rate));
            check(pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2)); check(pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,4));
            check(pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,sound_rate*4));
            check(writer->SetInputMediaType(sound,pcm.Get(),nullptr)); has_sound=true;
        }
        check(writer->BeginWriting());
    }
    void write(DWORD target,const void* bytes,size_t size,LONGLONG timestamp,LONGLONG duration) {
        ComPtr<IMFMediaBuffer> buffer; check(MFCreateMemoryBuffer(static_cast<DWORD>(size),&buffer));
        BYTE* data{}; check(buffer->Lock(&data,nullptr,nullptr)); memcpy(data,bytes,size); check(buffer->Unlock());
        check(buffer->SetCurrentLength(static_cast<DWORD>(size)));
        ComPtr<IMFSample> sample; check(MFCreateSample(&sample)); check(sample->AddBuffer(buffer.Get()));
        check(sample->SetSampleTime(timestamp)); check(sample->SetSampleDuration(duration));
        std::lock_guard guard(lock); if (writer) check(writer->WriteSample(target,sample.Get()));
    }
    void add(const std::vector<BYTE>& pixels,LONGLONG timestamp,LONGLONG duration) { write(stream,pixels.data(),pixels.size(),timestamp,duration); }
    // Hands the picture over; it is empty afterwards. On the card it is shown from its time on until another one arrives.
    void add(Picture& picture,LONGLONG timestamp,LONGLONG duration) {
        if (!card) { add(picture.bytes,timestamp,duration); picture.bytes.clear(); return; }
        const auto at=nearest(timestamp); show_until(at); held=std::move(picture.on_card); held_shown=false; show_until(at+1);
    }
    CardPicture::Finished encoded() {
        MF_SINK_WRITER_STATISTICS s{sizeof(s)}; std::lock_guard guard(lock);
        if (!writer || FAILED(writer->GetStatistics(stream,&s))) return {};
        return {s.qwNumSamplesEncoded,s.qwNumSamplesEncoded?s.llLastTimestampEncoded-time_of(5):0};
    }
    LONGLONG time_of(LONGLONG at) const { return at*10000000/rate; }
    LONGLONG nearest(LONGLONG time) const { return (time*rate+5000000)/10000000; }
    // On the card: fills the places that no picture taken from now on can get. Called on every turn of the loop, also in a
    // pause, so that a long still never has to be caught up with at once.
    void fill(LONGLONG now) { show_until(nearest(now)); }
    void show_until(LONGLONG end) {
        if (!card || !held) return;
        for (;place<end;++place) {
            if (alive) alive();
            const auto shown=held_shown?card->again(held,patience_ms):held;
            if (!shown) { skipped+=end-place; place=end; return; }  // the last picture stays up longer
            push(shown,place); if (held_shown) ++repeated; held_shown=true;
        }
    }
    void push(CardPicture::Held picture,LONGLONG at) {
        const auto before=last; const auto before_at=last_place;
        { std::lock_guard guard(lock); write_last(at); last=std::move(picture); last_place=at; }
        if (before) card->given(before,time_of(before_at));
    }
    // Under the lock. end: the place at which something else is shown.
    void write_last(LONGLONG end) {
        if (!last || !writer) return;
        const auto sample=card->sample(last,time_of(last_place),time_of(std::max(end,last_place+1))-time_of(last_place)); last.reset();
        check(writer->WriteSample(stream,sample.Get()));
    }
    // The end of the video: the last picture is shown at least once.
    void finish_pictures(LONGLONG now) { fill(now); if (!held_shown) show_until(place+1); std::lock_guard guard(lock); write_last(place); }
    // A video that did not open: nothing of it is kept.
    void abandon() { writer.Reset(); has_sound=false; release(); }
    // Before Media Foundation shuts down, on the thread that adds pictures.
    void release() { alive=nullptr; held.reset(); last.reset(); card.reset(); }
    // Interleaved stereo 16-bit frames.
    void add_sound(const int16_t* frames,size_t count,LONGLONG timestamp,LONGLONG duration) { write(sound,frames,count*4,timestamp,duration); }
    // at_once: after a stall or an error. The newest picture is given up then: a blocked driver would hold up the end of the file with it.
    void close(bool at_once=false) { std::lock_guard guard(lock); if (writer) { if (!at_once) write_last(last_place+1); const auto result=writer->Finalize(); writer.Reset(); check(result); } }
};
// A capture call that never returns must not cost the part (19 Oct 2026: SteamVR lost the headset, the mirror
// read blocked, the game closed unseen and SteamVR's shutdown ended the recorder before Finalize). The loop
// beats once per pass, at most ~100 ms apart; after stall_ms without a beat, on_stall runs on this thread.
struct Watchdog {
    std::atomic<int64_t> beat{0}; std::atomic<uint64_t> frames{0}; std::atomic<bool> done{false};
    std::thread worker; int64_t stall_ms{8000};
    void start(std::function<void()> on_stall) {
        beat=GetTickCount64();
        worker=std::thread([this,on_stall] {
            while (!done) {
                Sleep(250);
                if (!done && int64_t(GetTickCount64())-beat.load()>stall_ms) { on_stall(); return; }
            }
        });
    }
    void pulse() { beat=GetTickCount64(); }
    void finish() { done=true; if (worker.joinable()) worker.join(); }
    ~Watchdog() { finish(); }
};
// GPU memory while recording (1.2.7), once a second on its own thread, into gpu.jsonl: the graphics card's dedicated
// memory in use (every process) and the game's share, from the Windows "GPU Adapter Memory" and "GPU Process Memory"
// counters, with the game's frame rate over that second. Owner, 25 Oct 2026: in full VR the game could sink to a few
// fps until it was closed, and a driver reset (Win + Ctrl + Shift + B) sometimes helped, which points at a full card.
static bool contains_nocase(std::wstring text,std::wstring part) {
    for (auto* s : {&text,&part}) for (auto& c : *s) c=static_cast<wchar_t>(towlower(c));
    return text.find(part)!=std::wstring::npos;
}
struct GpuMemory {
    PDH_HQUERY query{}; PDH_HCOUNTER adapter{},process{}; std::wstring luid; bool ok{};
    void open(LUID id,DWORD pid) {
        wchar_t text[64]; swprintf_s(text,L"luid_0x%08X_0x%08X",static_cast<unsigned>(id.HighPart),static_cast<unsigned>(id.LowPart));
        luid=text;
        if (PdhOpenQueryW(nullptr,0,&query)!=ERROR_SUCCESS) { query=nullptr; return; }
        const std::wstring game=L"\\GPU Process Memory(pid_"+std::to_wstring(pid)+L"_*)\\Dedicated Usage";
        ok=PdhAddEnglishCounterW(query,L"\\GPU Adapter Memory(*)\\Dedicated Usage",0,&adapter)==ERROR_SUCCESS &&
           PdhAddEnglishCounterW(query,game.c_str(),0,&process)==ERROR_SUCCESS && PdhCollectQueryData(query)==ERROR_SUCCESS;
    }
    ~GpuMemory() { if (query) PdhCloseQuery(query); }
    // The counter's instances on this graphics card, summed, in MB (-1 when there is no reading).
    double sum(PDH_HCOUNTER counter) const {
        DWORD bytes=0,count=0;
        if (PdhGetFormattedCounterArrayW(counter,PDH_FMT_LARGE,&bytes,&count,nullptr)!=PDH_MORE_DATA || !bytes) return -1;
        std::vector<BYTE> buffer(bytes); auto* items=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (PdhGetFormattedCounterArrayW(counter,PDH_FMT_LARGE,&bytes,&count,items)!=ERROR_SUCCESS) return -1;
        double total=0; bool any=false;
        for (DWORD i=0;i<count;++i) {
            const auto status=items[i].FmtValue.CStatus;
            if ((status!=PDH_CSTATUS_VALID_DATA && status!=PDH_CSTATUS_NEW_DATA) || !contains_nocase(items[i].szName,luid)) continue;
            total+=double(items[i].FmtValue.largeValue); any=true;
        }
        return any?total/1048576.0:-1;
    }
    bool read(double& adapter_mb,double& game_mb) {
        if (!ok || PdhCollectQueryData(query)!=ERROR_SUCCESS) return false;
        adapter_mb=sum(adapter); game_mb=sum(process); return adapter_mb>=0;
    }
};
struct GpuLog {
    std::atomic<uint32_t> frame{0}; std::atomic<bool> framed{false},done{false};
    std::thread worker; double total_mb{},peak_mb{-1},game_peak_mb{-1}; uint64_t rows{}; bool readable{};
    // Called by the capture loop with the game's frame index.
    void note(uint32_t index) { frame=index; framed=true; }
    void start(const std::filesystem::path& file,LUID id,DWORD pid,double card_mb,std::chrono::steady_clock::time_point begin) {
        total_mb=card_mb;
        worker=std::thread([this,file,id,pid,begin] {
            GpuMemory memory; memory.open(id,pid);
            std::ofstream out(file,std::ios::binary);
            uint32_t last_frame=0; bool have=false; auto last=std::chrono::steady_clock::now();
            while (!done) {
                for (int i=0;i<10 && !done;++i) Sleep(100);
                const auto now=std::chrono::steady_clock::now();
                double card=-1,game=-1; const bool got=memory.read(card,game);
                Json row{{"video_seconds",std::chrono::duration<double>(now-begin).count()}};
                if (got) {
                    readable=true; peak_mb=std::max(peak_mb,card); game_peak_mb=std::max(game_peak_mb,game);
                    row["gpu_memory_mb"]=std::lround(card); row["game_gpu_memory_mb"]=game>=0?Json(std::lround(game)):Json(nullptr);
                }
                if (framed) {
                    const uint32_t index=frame;
                    if (have) row["game_fps"]=std::round(10.0*static_cast<uint32_t>(index-last_frame)/std::chrono::duration<double>(now-last).count())/10.0;
                    last_frame=index; have=true;
                }
                last=now;
                if (out) { out<<row.dump()<<'\n'; out.flush(); ++rows; }
            }
        });
    }
    void finish() { done=true; if (worker.joinable()) worker.join(); }
    ~GpuLog() { finish(); }
    Json report() const {
        Json r{{"file","gpu.jsonl"},{"card_mb",std::lround(total_mb)}};
        if (!readable) { r["error"]="Windows GPU memory counters unavailable"; return r; }
        r["peak_mb"]=std::lround(peak_mb); r["game_peak_mb"]=game_peak_mb>=0?Json(std::lround(game_peak_mb)):Json(nullptr);
        return r;
    }
};
// A small file that is on the disk, whole, when this returns: written beside it first, then put in its place. The blue
// screen of 1 Jan 2027 left recording.json with its length and nothing but zeros in it.
static void save_report(const std::filesystem::path& path,const Json& report) {
    const auto text=report.dump(2)+'\n'; auto beside=path; beside+=L".new";
    const HANDLE file=CreateFileW(beside.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    DWORD wrote{}; bool good=file!=INVALID_HANDLE_VALUE && WriteFile(file,text.data(),DWORD(text.size()),&wrote,nullptr) && wrote==text.size() && FlushFileBuffers(file);
    if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    good=good && MoveFileExW(beside.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    if (!good) { DeleteFileW(beside.c_str()); std::ofstream(path)<<text; }
}
// While a part runs, looked at every 5 s: is the drive nearly full (a part can be 10 GB, the launcher only looks between
// parts)? And what was recorded so far is put on the disk itself, so that a crash of the PC costs seconds.
struct DiskWatch {
    std::filesystem::path folder; HANDLE video=INVALID_HANDLE_VALUE; ULONGLONG at{},least=2048; std::atomic<bool> done{false}; std::atomic<bool> low{false}; std::thread worker;
    void start(const std::filesystem::path& out,const std::filesystem::path& file) {
        folder=out; wchar_t asked[16]{}; if (GetEnvironmentVariableW(L"WUWA_RECORDER_MIN_FREE_MB",asked,16)) least=_wtoi64(asked);
        video=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        worker=std::thread([this] {
            while (true) {
                ULARGE_INTEGER free{}; if (GetDiskFreeSpaceExW(folder.c_str(),&free,nullptr,nullptr) && free.QuadPart/1048576<least) low=true;
                for (int i=0;i<50 && !done;++i) Sleep(100);
                if (done) return; if (video!=INVALID_HANDLE_VALUE) FlushFileBuffers(video);
            }
        });
    }
    void finish() { done=true; if (worker.joinable()) worker.join(); if (video!=INVALID_HANDLE_VALUE) CloseHandle(video); video=INVALID_HANDLE_VALUE; }
    ~DiskWatch() { finish(); }
};
// After a stall: the report first (the launcher reads it), then Finalize for at most 5 s (the fragments already
// play without it), then exit. A blocked OpenVR or D3D call keeps the process from ending any other way.
[[noreturn]] static void end_stalled(const std::filesystem::path& out,Json report,Encoder& encoder) {
    report["status"]="recorded"; report["end_reason"]="recorder_stalled";
    if (!report.contains("stall_note")) report["stall_note"]="The capture loop stopped responding (SteamVR or the headset went away); the video ends at the last saved fragment.";
    try { save_report(out/L"recording.json",report); } catch (...) {}
    std::atomic<bool> closed{false};
    std::thread([&encoder,&closed] { try { encoder.close(true); } catch (...) {} closed=true; }).detach();
    for (int i=0;i<50 && !closed;++i) Sleep(100);
    std::cout<<report.dump()<<std::endl;
    ExitProcess(0);
}
// The frames and sound samples a file gives back (self-tests: a recording whose writer was killed).
static std::pair<uint64_t,uint64_t> readable_samples(const std::filesystem::path& path) {
    uint64_t counts[2]{};
    for (int i=0;i<2;++i) {
        ComPtr<IMFSourceReader> reader; check(MFCreateSourceReaderFromURL(path.c_str(),nullptr,&reader));
        const DWORD stream=i?DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM):DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        for (;;) {
            DWORD actual{},flags{}; LONGLONG time{}; ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(stream,0,&actual,&flags,&time,&sample))) break;
            if (flags&(MF_SOURCE_READERF_ENDOFSTREAM|MF_SOURCE_READERF_ERROR)) break;
            if (sample) ++counts[i];
        }
    }
    return {counts[0],counts[1]};
}
// Now on the performance counter, in the 100-ns units WASAPI stamps each packet with.
static LONGLONG qpc_100ns() {
    LARGE_INTEGER count{},frequency{}; QueryPerformanceCounter(&count); QueryPerformanceFrequency(&frequency);
    return count.QuadPart/frequency.QuadPart*10000000+count.QuadPart%frequency.QuadPart*10000000/frequency.QuadPart;
}
static std::string utf8(const wchar_t* text) {
    if (!text || !*text) return {};
    const int size=WideCharToMultiByte(CP_UTF8,0,text,-1,nullptr,0,nullptr,nullptr);
    if (size<=1) return {};
    std::string out(size_t(size),'\0'); WideCharToMultiByte(CP_UTF8,0,text,-1,out.data(),size,nullptr,nullptr);
    out.resize(size_t(size-1)); return out;
}
// PKEY_Device_FriendlyName ("Headset Microphone (Index)"), spelled out instead of pulling in initguid.
static const PROPERTYKEY device_friendly_name{{0xa45c254e,0xdf1c,0x4efd,{0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0}},14};
static std::string device_name(IMMDevice* device) {
    ComPtr<IPropertyStore> store; PROPVARIANT value; PropVariantInit(&value); std::string name;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ,&store)) && SUCCEEDED(store->GetValue(device_friendly_name,&value))
        && value.vt==VT_LPWSTR) name=utf8(value.pwszVal);
    PropVariantClear(&value); return name;
}
static std::string device_id(IMMDevice* device) {
    LPWSTR id{}; std::string out;
    if (SUCCEEDED(device->GetId(&id))) { out=utf8(id); CoTaskMemFree(id); }
    return out;
}
// The microphones Windows has switched on (active capture endpoints), for the launcher's list; "default" marks the
// one Windows records from by default.
static Json list_microphones() {
    ComPtr<IMMDeviceEnumerator> devices;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)));
    std::string preferred;
    { ComPtr<IMMDevice> device; if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eCapture,eConsole,&device))) preferred=device_id(device.Get()); }
    ComPtr<IMMDeviceCollection> all; check(devices->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&all));
    UINT count{}; check(all->GetCount(&count));
    Json list=Json::array();
    for (UINT i=0;i<count && i<32;++i) {
        ComPtr<IMMDevice> device; if (FAILED(all->Item(i,&device))) continue;
        const auto id=device_id(device.Get()); if (id.empty() || id.size()>200) continue;
        list.push_back({{"id",id},{"name",device_name(device.Get())},{"default",id==preferred}});
    }
    return list;
}
// The sound track (1.2.6): lanes of stereo frames that their sources place on the picture's clock (lane 0: what the PC
// plays, lane 1: the microphone). The mix goes out lag_seconds behind real time, so a packet that arrives a little late
// still lands at its own time; where nothing was placed there is silence. Each lane times its gain; the sum is limited
// softly above 0.9 so a loud voice over loud game sound does not crackle.
struct Mixer {
    static constexpr double lag_seconds=0.3;
    struct Lane { std::vector<float> frames; float gain{1},peak{}; uint64_t heard{},late{}; };  // frames[2*(track frame-written)+side]
    UINT rate{48000}; Lane lanes[2]; uint64_t written{};
    // out: the mix, stereo 16-bit frames from track frame `first`. game: what the PC plays alone (stereo); voice: the
    // microphone alone (mono). Both raw, without the microphone's gain, for Separate sound files.
    std::function<void(const int16_t*,size_t,uint64_t)> out; std::function<void(const int16_t*,size_t)> game,voice;
    std::mutex lock; std::vector<int16_t> mixed,alone,game_alone;
    static float limit(float v) { const float a=std::fabs(v); return a<=0.9f?v:std::copysign(0.9f+0.1f*std::tanh((a-0.9f)/0.1f),v); }
    static int16_t pcm(float v) { return static_cast<int16_t>(std::lround(limit(v)*32767.0f)); }
    void place(int lane,int64_t at,const float* stereo,size_t count) {
        std::lock_guard guard(lock); auto& l=lanes[lane];
        if (at<0) { const auto skip=std::min<uint64_t>(count,uint64_t(-at)); stereo+=skip*2; count-=size_t(skip); at=0; }  // before the start
        if (uint64_t(at)<written) {  // mixed already: too late
            const auto skip=std::min<uint64_t>(count,written-uint64_t(at)); l.late+=skip; stereo+=skip*2; count-=size_t(skip); at=int64_t(written);
        }
        if (!count) return;
        const size_t from=size_t(uint64_t(at)-written)*2;
        if (l.frames.size()<from+count*2) l.frames.resize(from+count*2,0.0f);
        std::copy(stereo,stereo+count*2,l.frames.begin()+ptrdiff_t(from)); l.heard+=count;
        for (size_t i=0;i<count*2;++i) l.peak=std::max(l.peak,std::fabs(stereo[i]));
    }
    // Hands out track frames [written, upto).
    void mix_until(uint64_t upto) {
        std::lock_guard guard(lock);
        if (upto<=written) return;
        const size_t count=size_t(upto-written);
        mixed.assign(count*2,0);
        for (size_t i=0;i<count*2;++i) {
            float v=0; for (const auto& l:lanes) if (i<l.frames.size()) v+=l.frames[i]*l.gain;
            mixed[i]=pcm(v);
        }
        if (game) { const auto& g=lanes[0].frames; game_alone.resize(count*2); for (size_t i=0;i<count*2;++i) game_alone[i]=pcm(i<g.size()?g[i]:0.0f); }
        if (voice) { const auto& m=lanes[1].frames; alone.resize(count); for (size_t i=0;i<count;++i) alone[i]=pcm(i*2<m.size()?m[i*2]:0.0f); }
        for (auto& l:lanes) l.frames.erase(l.frames.begin(),l.frames.begin()+ptrdiff_t(std::min(l.frames.size(),count*2)));
        const auto first=written; written=upto;
        if (out) out(mixed.data(),count,first);
        if (game) game(game_alone.data(),count);
        if (voice) voice(alone.data(),count);
    }
};
// One sound source: the default output by loopback, or a microphone. Loopback is what the PC plays (the headset while
// SteamVR runs). Windows 10 cannot capture one process alone (process loopback needs build 20348), so voice chat and
// notifications are recorded too; the recording menus say so. Loopback delivers nothing while nothing plays.
struct SoundSource {
    ComPtr<IAudioClient> client; ComPtr<IAudioCaptureClient> capture;
    UINT source_rate{},channels{},bits{}; bool floats{},loopback{};
    std::string name,error; uint64_t discontinuities{};
    std::thread worker; std::atomic<bool> stopping{false};
    ~SoundSource() { stop(); }
    // microphone: empty for loopback, "default" for the one Windows records from by default, or an endpoint ID.
    bool open(const std::wstring& microphone={}) {
        loopback=microphone.empty();
        try {
            ComPtr<IMMDeviceEnumerator> devices;
            check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)));
            ComPtr<IMMDevice> device;
            if (loopback) check(devices->GetDefaultAudioEndpoint(eRender,eConsole,&device));
            else if (microphone==L"default") {
                if (FAILED(devices->GetDefaultAudioEndpoint(eCapture,eConsole,&device))) throw std::runtime_error("no microphone is switched on in Windows");
            } else {
                DWORD state{};
                if (FAILED(devices->GetDevice(microphone.c_str(),&device)) || FAILED(device->GetState(&state)) || state!=DEVICE_STATE_ACTIVE)
                    throw std::runtime_error("the chosen microphone is not connected");
                // Only a capture endpoint is a microphone (an output's ID would record what it plays).
                ComPtr<IMMEndpoint> endpoint; EDataFlow flow{};
                if (FAILED(device.As(&endpoint)) || FAILED(endpoint->GetDataFlow(&flow)) || flow!=eCapture)
                    throw std::runtime_error("the chosen device is not a microphone");
            }
            name=device_name(device.Get());
            check(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(client.GetAddressOf())));
            WAVEFORMATEX* mix{}; check(client->GetMixFormat(&mix));
            source_rate=mix->nSamplesPerSec; channels=mix->nChannels; bits=mix->wBitsPerSample;
            WORD tag=mix->wFormatTag;
            if (tag==WAVE_FORMAT_EXTENSIBLE) tag=static_cast<WORD>(reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->SubFormat.Data1);
            floats=tag==WAVE_FORMAT_IEEE_FLOAT && bits==32;
            const bool pcm=tag==WAVE_FORMAT_PCM && (bits==16 || bits==24 || bits==32);
            HRESULT initialized=E_FAIL;
            if ((floats || pcm) && channels>=1)
                initialized=client->Initialize(AUDCLNT_SHAREMODE_SHARED,loopback?AUDCLNT_STREAMFLAGS_LOOPBACK:0,10000000,0,mix,nullptr);
            CoTaskMemFree(mix);
            if (!floats && !pcm) throw std::runtime_error(loopback?"unsupported output format":"unsupported microphone format");
            check(initialized); check(client->GetService(IID_PPV_ARGS(&capture)));
            return true;
        } catch (const std::exception& e) { error=e.what(); client.Reset(); capture.Reset(); return false; }
    }
    // start: the picture's time zero, from qpc_100ns(), the clock of each packet. Packets follow one another on the
    // track; the clock decides only after a gap (nothing played) or when the device's clock drifted from it.
    void begin(Mixer& mixer,int lane,LONGLONG start) {
        worker=std::thread([this,&mixer,lane,start] {
            const bool com_ok=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
            try {
                check(client->Start());
                const UINT rate=mixer.rate; std::vector<float> stereo,out; double phase=0,next=-1; float last[2]{};
                while (!stopping) {
                    Sleep(10);
                    UINT32 waiting{};
                    while (!stopping && SUCCEEDED(capture->GetNextPacketSize(&waiting)) && waiting) {
                        BYTE* data{}; UINT32 count{}; DWORD flags{}; UINT64 position{},clock{};
                        check(capture->GetBuffer(&data,&count,&flags,&position,&clock));
                        if (flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++discontinuities;
                        stereo.assign(size_t(count)*2,0.0f);
                        if (!(flags&AUDCLNT_BUFFERFLAGS_SILENT)) for (UINT32 i=0;i<count;++i) {
                            const auto sample=[&](UINT c) {
                                const BYTE* at=data+(size_t(i)*channels+c)*(bits/8);
                                if (floats) return *reinterpret_cast<const float*>(at);
                                if (bits==16) return *reinterpret_cast<const int16_t*>(at)/32768.0f;
                                if (bits==24) return float((int32_t(at[0])<<8|int32_t(at[1])<<16|int32_t(at[2])<<24)>>8)/8388608.0f;
                                return *reinterpret_cast<const int32_t*>(at)/2147483648.0f;
                            };
                            if (loopback) for (UINT c=0;c<2;++c) stereo[size_t(i)*2+c]=std::clamp(sample(std::min(c,channels-1)),-1.0f,1.0f);
                            else {  // a microphone is one voice: its channels averaged, on both sides
                                float sum=0; for (UINT c=0;c<channels;++c) sum+=sample(c);
                                stereo[size_t(i)*2]=stereo[size_t(i)*2+1]=std::clamp(sum/float(channels),-1.0f,1.0f);
                            }
                        }
                        check(capture->ReleaseBuffer(count));
                        const float* frames=stereo.data(); size_t frame_count=count;
                        if (source_rate!=rate && count) {
                            // Linear resampling to the track's rate, continuous across packets.
                            const double step=double(source_rate)/rate; out.clear();
                            for (;phase<double(count);phase+=step) {
                                const auto i=static_cast<size_t>(std::floor(phase)); const double f=phase-std::floor(phase);
                                for (int c=0;c<2;++c) {
                                    const double a=i==0?last[c]:stereo[(i-1)*2+c], b=stereo[i*2+c];
                                    out.push_back(static_cast<float>(a+(b-a)*f));
                                }
                            }
                            phase-=double(count); last[0]=stereo[(count-1)*2]; last[1]=stereo[(count-1)*2+1];
                            frames=out.data(); frame_count=out.size()/2;
                        }
                        // Where this packet belongs on the picture's clock, in track frames (a packet without a valid
                        // time ends now).
                        const double at=(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)
                            ? double(qpc_100ns()-start)*rate/1e7-double(frame_count) : (double(clock)-double(start))*rate/1e7;
                        if (next<0 || at>next+rate*0.02 || at<next-rate*0.05) next=at;
                        if (frame_count) mixer.place(lane,std::llround(next),frames,frame_count);
                        next+=double(frame_count);
                    }
                }
            } catch (const std::exception& e) { error=e.what(); }
            client->Stop();
            if (com_ok) CoUninitialize();
        });
    }
    void stop() { stopping=true; if (worker.joinable()) worker.join(); }
};
// One source alone, 16-bit at the track's rate and timing, beside the video (Separate sound files): game.wav (what the
// PC plays, stereo) and microphone.wav (mono), so an edit can change either level or leave one out. The header is
// rewritten every second, so a recorder that dies still leaves a file that plays.
struct Wav {
    std::ofstream file; UINT rate{},channels{1}; uint64_t frames{},unsaved{};
    bool open(const std::filesystem::path& path,UINT sample_rate,UINT channel_count) {
        rate=sample_rate; channels=channel_count; file.open(path,std::ios::binary); if (!file) return false;
        header(); return bool(file);
    }
    void header() {
        const auto data=static_cast<uint32_t>(std::min<uint64_t>(frames*2*channels,0xFFFFFF00ull));
        const auto u32=[&](uint32_t v) { file.write(reinterpret_cast<const char*>(&v),4); };
        const auto u16=[&](uint16_t v) { file.write(reinterpret_cast<const char*>(&v),2); };
        file.seekp(0); file.write("RIFF",4); u32(36+data); file.write("WAVEfmt ",8); u32(16); u16(1); u16(static_cast<uint16_t>(channels));
        u32(rate); u32(rate*2*channels); u16(static_cast<uint16_t>(2*channels)); u16(16); file.write("data",4); u32(data);
        file.seekp(0,std::ios::end); file.flush(); unsaved=0;
    }
    // count frames of `channels` interleaved samples.
    void add(const int16_t* samples,size_t count) {
        if (!file.is_open()) return;
        file.write(reinterpret_cast<const char*>(samples),static_cast<std::streamsize>(count*2*channels)); frames+=count;
        if ((unsaved+=count)>=rate) header();
    }
    void close() { if (file.is_open()) { header(); file.close(); } }
};
// What the video's sound track records: what the PC plays and/or a microphone, mixed (see Mixer).
struct Sound {
    Mixer mixer; SoundSource pc,mic; Wav game,voice;
    bool pc_on{},mic_on{},begun{}; int volume{100}; std::string error,game_file,voice_file;
    std::thread pump; std::atomic<bool> stopping{false}; LONGLONG started{};
    ~Sound() { stop(); }
    // with_pc: what the PC plays. microphone: empty for none, "default" or an endpoint ID; mic_volume in percent.
    // True when there is a track to record; a source that could not open says why in its error.
    bool open(bool with_pc,const std::wstring& microphone={},int mic_volume=100) {
        if (with_pc) pc_on=pc.open();
        if (!microphone.empty()) mic_on=mic.open(microphone);
        const auto& lead=pc_on?pc:mic;
        mixer.rate=lead.source_rate==44100?44100u:48000u;  // anything else is resampled to 48 kHz
        volume=mic_volume; mixer.lanes[1].gain=float(mic_volume)/100.0f;
        return pc_on || mic_on;
    }
    // out: where the mix goes. game_path / voice_path: each source's own file (none when empty).
    void begin(std::function<void(const int16_t*,size_t,uint64_t)> out,LONGLONG start,const std::filesystem::path& game_path={},
               const std::filesystem::path& voice_path={}) {
        mixer.out=std::move(out); started=start; begun=true;
        if (pc_on && !game_path.empty() && game.open(game_path,mixer.rate,2)) {
            game_file=game_path.filename().string(); mixer.game=[this](const int16_t* frames,size_t count) { game.add(frames,count); };
        }
        if (mic_on && !voice_path.empty() && voice.open(voice_path,mixer.rate,1)) {
            voice_file=voice_path.filename().string(); mixer.voice=[this](const int16_t* samples,size_t count) { voice.add(samples,count); };
        }
        if (pc_on) pc.begin(mixer,0,start);
        if (mic_on) mic.begin(mixer,1,start);
        pump=std::thread([this] {
            try {
                while (!stopping) {
                    Sleep(50);
                    const double upto=double(qpc_100ns()-started)*mixer.rate/1e7-Mixer::lag_seconds*mixer.rate;
                    if (upto>0) mixer.mix_until(static_cast<uint64_t>(upto));
                }
            } catch (const std::exception& e) { error=e.what(); }
        });
    }
    void begin(Encoder& encoder,LONGLONG start,const std::filesystem::path& game_path={},const std::filesystem::path& voice_path={}) {
        begin([this,&encoder](const int16_t* frames,size_t count,uint64_t first) {
            encoder.add_sound(frames,count,static_cast<LONGLONG>(double(first)*1e7/mixer.rate),static_cast<LONGLONG>(double(count)*1e7/mixer.rate));
        },start,game_path,voice_path);
    }
    void stop() { pc.stop(); mic.stop(); stopping=true; if (pump.joinable()) pump.join(); }
    // Before the encoder closes: everything placed, then silence up to now, so the track lasts as long as the picture
    // (and a recording where nothing played still has samples; the sink writer refuses to finish a track without any).
    void finish() {
        stop();
        if (!begun) return;
        if (error.empty()) {
            try { mixer.mix_until(static_cast<uint64_t>(std::max(0.0,double(qpc_100ns()-started)*mixer.rate/1e7))); }
            catch (const std::exception& e) { error=e.what(); }
        }
        game.close(); voice.close();
    }
    double seconds() const { return double(mixer.written)/mixer.rate; }
};
struct Eye {
    vr::IVRCompositor* compositor{}; ID3D11ShaderResourceView* view{};
    ComPtr<ID3D11Texture2D> texture; UINT width{},height{}; bool bgra{},srgb{};
    ~Eye() { if (view) compositor->ReleaseMirrorTextureD3D11(view); }
    void open(vr::IVRCompositor* c,ID3D11Device* device,int eye) {
        compositor=c;
        const auto result=c->GetMirrorTextureD3D11(static_cast<vr::EVREye>(eye),device,reinterpret_cast<void**>(&view));
        if (result || !view) throw std::runtime_error("Mirror unavailable "+std::to_string(result));
        ComPtr<ID3D11Resource> resource; view->GetResource(&resource); check(resource.As(&texture));
        D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc); width=desc.Width; height=desc.Height;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{}; view->GetDesc(&vd);
        bgra=vd.Format==DXGI_FORMAT_B8G8R8A8_UNORM || vd.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        srgb=vd.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || vd.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        const bool rgba=vd.Format==DXGI_FORMAT_R8G8B8A8_UNORM || vd.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if ((!bgra&&!rgba)||desc.SampleDesc.Count!=1||desc.ArraySize!=1||desc.MipLevels!=1||!width||!height)
            throw std::runtime_error("Unsupported mirror format");
    }
};
// Media Foundation draws with the same context from its own threads: a row of calls that belong together holds it.
struct Alone {
    ComPtr<ID3D10Multithread> guard;
    explicit Alone(ID3D11DeviceContext* context) { if (SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&guard)))) guard->Enter(); }
    ~Alone() { if (guard) guard->Leave(); }
    Alone(const Alone&)=delete; Alone& operator=(const Alone&)=delete;
};
// What a drawer leaves on the card: the finished picture, a view of it for the encoder's conversion, and the texture
// main memory reads it through (the older path, the tests and the check of the first picture).
struct Drawn {
    ComPtr<ID3D11Texture2D> target,staging; ComPtr<ID3D11ShaderResourceView> shown; UINT width{},height{};
    void bytes(ID3D11DeviceContext* context,std::vector<BYTE>& out) const {
        context->CopyResource(staging.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE map{}; check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
        out.resize(static_cast<size_t>(width)*height*4);
        for (UINT y=0;y<height;++y) memcpy(out.data()+static_cast<size_t>(y)*width*4,
            static_cast<const BYTE*>(map.pData)+static_cast<size_t>(y)*map.RowPitch,width*4);
        context->Unmap(staging.Get(),0);
    }
    // False when the encoder still holds every texture of the pool: leave this picture out, the video keeps the last one.
    bool take(ID3D11DeviceContext* context,Encoder& encoder,Picture& out,DWORD patience_ms=100) const {
        if (!encoder.card) { bytes(context,out.bytes); return true; }
        out.on_card=encoder.card->make(shown.Get(),patience_ms); return out.on_card!=nullptr;
    }
};
static ComPtr<ID3D11ShaderResourceView> shown_view(ID3D11Device* device,ID3D11Texture2D* texture) {
    // The stored values as they are, whatever the draw target's view made of them.
    D3D11_SHADER_RESOURCE_VIEW_DESC d{}; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM; d.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D; d.Texture2D.MipLevels=1;
    ComPtr<ID3D11ShaderResourceView> view; check(device->CreateShaderResourceView(texture,&d,&view)); return view;
}
// Resize each eye on the GPU, then read back only the final SBS dimensions.
// The former CPU bilinear loop read full 2700x2880 mirrors and managed only
// ~10.7 new captures/sec in the owner's first 30-fps recording.
struct StereoResize : Drawn {
    ComPtr<ID3D11RenderTargetView> linear,srgb;
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    void open(ID3D11Device* device,UINT eye_width,UINT eye_height) {
        width=eye_width*2; height=eye_height;
        D3D11_TEXTURE2D_DESC d{}; d.Width=width; d.Height=height; d.MipLevels=d.ArraySize=1;
        d.Format=DXGI_FORMAT_B8G8R8A8_TYPELESS; d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&d,nullptr,&target)); shown=shown_view(device,target.Get());
        D3D11_RENDER_TARGET_VIEW_DESC rv{}; rv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
        rv.Format=DXGI_FORMAT_B8G8R8A8_UNORM; check(device->CreateRenderTargetView(target.Get(),&rv,&linear));
        rv.Format=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; check(device->CreateRenderTargetView(target.Get(),&rv,&srgb));
        d.BindFlags=0; d.Usage=D3D11_USAGE_STAGING; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&d,nullptr,&staging));
        constexpr char shader[]=R"(
struct V { float4 p:SV_Position; float2 uv:TEXCOORD0; };
V vert(uint id:SV_VertexID) { V v; v.uv=float2((id<<1)&2,id&2); v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1); return v; }
Texture2D eye:register(t0); SamplerState smp:register(s0);
float4 pixel(V v):SV_Target { return float4(eye.Sample(smp,v.uv).rgb,1); }
)";
        ComPtr<ID3DBlob> v,p,error;
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"vert","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&v,&error));
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"pixel","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&p,&error));
        check(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs));
        check(device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps));
        D3D11_SAMPLER_DESC s{}; s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP; s.MaxLOD=D3D11_FLOAT32_MAX;
        check(device->CreateSamplerState(&s,&sampler));
    }
    void read(ID3D11DeviceContext* context,ID3D11ShaderResourceView* left,ID3D11ShaderResourceView* right,
              bool left_srgb,bool right_srgb,std::vector<BYTE>& output) { draw(context,left,right,left_srgb,right_srgb); bytes(context,output); }
    void draw(ID3D11DeviceContext* context,ID3D11ShaderResourceView* left,ID3D11ShaderResourceView* right,bool left_srgb,bool right_srgb) {
        const Alone alone(context);
        context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0); context->PSSetShader(ps.Get(),nullptr,0);
        auto* smp=sampler.Get(); context->PSSetSamplers(0,1,&smp);
        ID3D11ShaderResourceView* eyes[]{left,right}; const bool encoded[]{left_srgb,right_srgb};
        for (int i=0;i<2;++i) {
            D3D11_VIEWPORT vp{float(i)*float(width)/2,0,float(width)/2,float(height),0,1}; context->RSSetViewports(1,&vp);
            auto* rtv=encoded[i]?srgb.Get():linear.Get(); context->OMSetRenderTargets(1,&rtv,nullptr);
            context->PSSetShaderResources(0,1,&eyes[i]); context->Draw(3,0);
        }
        ID3D11ShaderResourceView* empty{}; context->PSSetShaderResources(0,1,&empty);
        context->OMSetRenderTargets(0,nullptr,nullptr);
    }
};
// Showcase video: the left eye as a 16:9 camera on its optical axis, steadied, at the game's own frame rate.
// The per-eye mirror is what the headset shows (the HUD at its place included). It changes only when the game
// submits a frame (about 30 a second), so each new game frame is written once at the time it arrived, instead of
// the uneven repeats a fixed-rate capture makes (those judder).
struct Quat { double w{1},x{},y{},z{}; };
static Quat qmul(Quat a,Quat b) {
    return {a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z, a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
            a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x, a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w};
}
static Quat qconj(Quat q) { return {q.w,-q.x,-q.y,-q.z}; }
static Quat qnorm(Quat q) { const double n=std::sqrt(q.w*q.w+q.x*q.x+q.y*q.y+q.z*q.z); return n>0?Quat{q.w/n,q.x/n,q.y/n,q.z/n}:Quat{}; }
static double qangle(Quat a,Quat b) { return 2*std::acos(std::min(1.0,std::abs(a.w*b.w+a.x*b.x+a.y*b.y+a.z*b.z))); }
static Quat qslerp(Quat a,Quat b,double t) {
    double d=a.w*b.w+a.x*b.x+a.y*b.y+a.z*b.z; if (d<0) { b={-b.w,-b.x,-b.y,-b.z}; d=-d; }
    if (d>0.9995) return qnorm({a.w+(b.w-a.w)*t,a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t});
    const double th=std::acos(d),sn=std::sin(th),ka=std::sin((1-t)*th)/sn,kb=std::sin(t*th)/sn;
    return {a.w*ka+b.w*kb,a.x*ka+b.x*kb,a.y*ka+b.y*kb,a.z*ka+b.z*kb};
}
static Quat quat_from(const vr::HmdMatrix34_t& m) {
    const double a=m.m[0][0],b=m.m[0][1],c=m.m[0][2],d=m.m[1][0],e=m.m[1][1],f=m.m[1][2],g=m.m[2][0],h=m.m[2][1],i=m.m[2][2];
    const double trace=a+e+i; Quat q;
    if (trace>0) { const double k=std::sqrt(trace+1.0)*2; q={0.25*k,(h-f)/k,(c-g)/k,(d-b)/k}; }
    else if (a>e && a>i) { const double k=std::sqrt(1.0+a-e-i)*2; q={(h-f)/k,0.25*k,(b+d)/k,(c+g)/k}; }
    else if (e>i) { const double k=std::sqrt(1.0+e-a-i)*2; q={(c-g)/k,(b+d)/k,0.25*k,(f+h)/k}; }
    else { const double k=std::sqrt(1.0+i-a-e)*2; q={(d-b)/k,(c+g)/k,(f+h)/k,0.25*k}; }
    return qnorm(q);
}
// Rows of the rotation matrix of q (v' = q v q*), padded to float4 for the shader.
static void qrows(Quat q,float rows[3][4]) {
    const double w=q.w,x=q.x,y=q.y,z=q.z;
    const double m[3][3]{{1-2*(y*y+z*z),2*(x*y-w*z),2*(x*z+w*y)},{2*(x*y+w*z),1-2*(x*x+z*z),2*(y*z-w*x)},{2*(x*z-w*y),2*(y*z+w*x),1-2*(x*x+y*y)}};
    for (int r=0;r<3;++r) { for (int c=0;c<3;++c) rows[r][c]=float(m[r][c]); rows[r][3]=0; }
}
// The same rule as the plugin's steady desktop view (utility/WuWaSteadyView.hpp): follow the head with a time
// constant, and past a knee ease the lag towards the margin instead of stopping hard at it.
struct Steady {
    Quat smooth; double last{}; bool valid{};
    // The smoothed view's rotation in the actual view's frame (identity when there is nothing to smooth).
    Quat update(Quat actual,double now,double tau,double max_angle) {
        const double dt=now-last; last=now;
        if (!valid || dt>0.5 || dt<0 || qangle(smooth,actual)>0.6) { smooth=actual; valid=true; return {}; }
        if (dt>0) smooth=qnorm(qslerp(smooth,actual,1.0-std::exp(-dt/std::max(0.01,tau))));
        const double lag=qangle(smooth,actual),knee=0.6*max_angle;
        if (lag>knee) smooth=qnorm(qslerp(actual,smooth,(knee+(max_angle-knee)*std::tanh((lag-knee)/(max_angle-knee)))/lag));
        return qnorm(qmul(qconj(actual),smooth));
    }
};
// Draws one eye as seen from the steadied view into a 16:9 target (and a 32x32 fingerprint of the whole eye), and
// reads them back. Each output pixel is a ray of the steadied camera, turned into the rendered eye's frame and
// projected with the eye's tangents. OpenVR GetProjectionRaw gives left < 0 < right, and names the vertical sides
// the other way round from the picture: "top" is the downward tangent (negative) and "bottom" the upward one, which
// its own projection matrix puts on the first row (OpenXR's angleDown / angleUp, as UEVR logs them). Up to test 18
// the crop read top as up, so a headset with more view below than above recorded a view tilted down.
struct ShowcaseCrop : Drawn {
    struct Constants { float tangents[4]; float crop[4]; float rows[3][4]; };
    ComPtr<ID3D11Texture2D> print_target,print_staging;
    ComPtr<ID3D11RenderTargetView> linear,srgb,print_linear,print_srgb;
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps,print_ps;
    ComPtr<ID3D11SamplerState> sampler; ComPtr<ID3D11Buffer> constants;
    static void targets(ID3D11Device* device,UINT w,UINT h,ComPtr<ID3D11Texture2D>& tex,ComPtr<ID3D11Texture2D>& stage,
                        ComPtr<ID3D11RenderTargetView>& lin,ComPtr<ID3D11RenderTargetView>& enc) {
        D3D11_TEXTURE2D_DESC d{}; d.Width=w; d.Height=h; d.MipLevels=d.ArraySize=1;
        d.Format=DXGI_FORMAT_B8G8R8A8_TYPELESS; d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&d,nullptr,&tex));
        D3D11_RENDER_TARGET_VIEW_DESC rv{}; rv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
        rv.Format=DXGI_FORMAT_B8G8R8A8_UNORM; check(device->CreateRenderTargetView(tex.Get(),&rv,&lin));
        rv.Format=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; check(device->CreateRenderTargetView(tex.Get(),&rv,&enc));
        d.BindFlags=0; d.Usage=D3D11_USAGE_STAGING; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&d,nullptr,&stage));
    }
    void open(ID3D11Device* device,UINT w,UINT h) {
        width=w; height=h;
        targets(device,w,h,target,staging,linear,srgb); shown=shown_view(device,target.Get());
        targets(device,32,32,print_target,print_staging,print_linear,print_srgb);
        constexpr char shader[]=R"(
cbuffer C:register(b0) { float4 tangents; float4 crop; float4 row0; float4 row1; float4 row2; };
struct V { float4 p:SV_Position; float2 uv:TEXCOORD0; };
V vert(uint id:SV_VertexID) { V v; v.uv=float2((id<<1)&2,id&2); v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1); return v; }
Texture2D eye:register(t0); SamplerState smp:register(s0);
float4 pixel(V v):SV_Target {
    float3 ray=float3((v.uv.x*2-1)*crop.x+crop.z,(1-v.uv.y*2)*crop.y+crop.w,-1);
    float3 a=float3(dot(row0.xyz,ray),dot(row1.xyz,ray),dot(row2.xyz,ray));
    float2 t=a.xy/max(1e-4,-a.z);
    float2 uv=float2((t.x-tangents.x)/(tangents.y-tangents.x),(tangents.w-t.y)/(tangents.w-tangents.z));
    return float4(eye.Sample(smp,uv).rgb,1);
}
float4 whole(V v):SV_Target { return float4(eye.Sample(smp,v.uv).rgb,1); }
)";
        ComPtr<ID3DBlob> v,p,q,error;
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"vert","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&v,&error));
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"pixel","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&p,&error));
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"whole","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&q,&error));
        check(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs));
        check(device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps));
        check(device->CreatePixelShader(q->GetBufferPointer(),q->GetBufferSize(),nullptr,&print_ps));
        D3D11_SAMPLER_DESC sd{}; sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD=D3D11_FLOAT32_MAX;
        check(device->CreateSamplerState(&sd,&sampler));
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth=sizeof(Constants); bd.Usage=D3D11_USAGE_DYNAMIC;
        bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        check(device->CreateBuffer(&bd,nullptr,&constants));
    }
    static void read_back(ID3D11DeviceContext* context,ID3D11Texture2D* tex,ID3D11Texture2D* stage,UINT w,UINT h,std::vector<BYTE>& out) {
        context->CopyResource(stage,tex);
        D3D11_MAPPED_SUBRESOURCE map{}; check(context->Map(stage,0,D3D11_MAP_READ,0,&map));
        out.resize(static_cast<size_t>(w)*h*4);
        for (UINT y=0;y<h;++y) memcpy(out.data()+static_cast<size_t>(y)*w*4,static_cast<const BYTE*>(map.pData)+static_cast<size_t>(y)*map.RowPitch,w*4);
        context->Unmap(stage,0);
    }
    void draw(ID3D11DeviceContext* context,ID3D11ShaderResourceView* eye,bool encoded,ID3D11PixelShader* shader,
              ID3D11RenderTargetView* lin,ID3D11RenderTargetView* enc,UINT w,UINT h) {
        const Alone alone(context);
        context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0); context->PSSetShader(shader,nullptr,0);
        auto* smp=sampler.Get(); context->PSSetSamplers(0,1,&smp);
        auto* cb=constants.Get(); context->PSSetConstantBuffers(0,1,&cb);
        D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1}; context->RSSetViewports(1,&vp);
        auto* rtv=encoded?enc:lin; context->OMSetRenderTargets(1,&rtv,nullptr);
        context->PSSetShaderResources(0,1,&eye); context->Draw(3,0);
        ID3D11ShaderResourceView* empty{}; context->PSSetShaderResources(0,1,&empty); context->OMSetRenderTargets(0,nullptr,nullptr);
    }
    // Equal fingerprints mean the mirror still holds the same picture.
    void fingerprint(ID3D11DeviceContext* context,ID3D11ShaderResourceView* eye,bool encoded,std::vector<BYTE>& out) {
        draw(context,eye,encoded,print_ps.Get(),print_linear.Get(),print_srgb.Get(),32,32);
        read_back(context,print_target.Get(),print_staging.Get(),32,32,out);
    }
    // The whole eye, as the headset shows it, resized to the target (the one-eye video: no crop, no steadying).
    void draw_whole(ID3D11DeviceContext* context,ID3D11ShaderResourceView* eye,bool encoded) {
        draw(context,eye,encoded,print_ps.Get(),linear.Get(),srgb.Get(),width,height);
    }
    void whole(ID3D11DeviceContext* context,ID3D11ShaderResourceView* eye,bool encoded,std::vector<BYTE>& out) { draw_whole(context,eye,encoded); bytes(context,out); }
    void draw_crop(ID3D11DeviceContext* context,ID3D11ShaderResourceView* eye,bool encoded,const Constants& c) {
        const Alone alone(context);
        D3D11_MAPPED_SUBRESOURCE map{}; check(context->Map(constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map));
        memcpy(map.pData,&c,sizeof(c)); context->Unmap(constants.Get(),0);
        draw(context,eye,encoded,ps.Get(),linear.Get(),srgb.Get(),width,height);
    }
    void read(ID3D11DeviceContext* context,ID3D11ShaderResourceView* eye,bool encoded,const Constants& c,std::vector<BYTE>& out) { draw_crop(context,eye,encoded,c); bytes(context,out); }
};
// The crop: the eye's whole width less room on each side for the steady view to turn, at most 90 degrees across
// (trimmed from the wider side first), and 16:9. An eye sees further outwards than towards the nose, so the window
// sits off the axis on the outer side (a shifted lens, like an off-axis camera): test 18 kept it centred, which cut
// it to the narrow nasal side (65 degrees across on a headset that shows 89). Vertically the lens shifts by pitch
// (radians, negative looks lower), within the eye: people look below where the head points, and on the owner's
// headset level with the head read as too high and 23 degrees down as too low (test 18c, 17 Oct).
constexpr double showcase_default_pitch=-0.20943951023931956;  // 12 degrees down
struct ShowcaseFrame { double half_width{},half_height{},centre_x{},centre_y{}; };
static ShowcaseFrame showcase_frame(float left,float right,float top,float bottom,double room_angle,double pitch=0) {
    ShowcaseFrame f;
    double outer_left=std::atan(-double(left))-room_angle, outer_right=std::atan(double(right))-room_angle;
    const double up=std::atan(double(bottom))-room_angle, down=std::atan(-double(top))-room_angle;
    if (outer_left<=0.03 || outer_right<=0.03 || up<=0.03 || down<=0.03) throw std::runtime_error("Eye view too narrow for a showcase crop");
    if (double excess=outer_left+outer_right-1.5707963267948966; excess>0) {
        double& wider=outer_left>outer_right?outer_left:outer_right;
        const double even=std::min(excess,std::abs(outer_left-outer_right));
        wider-=even; excess-=even; outer_left-=excess/2; outer_right-=excess/2;
    }
    const double x0=-std::tan(outer_left), x1=std::tan(outer_right), y_up=std::tan(up), y_down=std::tan(down);
    f.half_width=(x1-x0)/2; f.centre_x=(x1+x0)/2; f.half_height=f.half_width*9.0/16.0;
    if (2*f.half_height>y_up+y_down) { f.half_height=(y_up+y_down)/2; f.half_width=f.half_height*16.0/9.0; }
    f.centre_y=std::clamp(std::tan(std::clamp(pitch,-1.0,1.0)),f.half_height-y_down,y_up-f.half_height);
    return f;
}
// SteamVR asks applications to quit before it shuts down, then ends those still running five seconds later.
static bool steamvr_quitting(vr::IVRSystem* system) {
    vr::VREvent_t event{};
    while (system->PollNextEvent(&event,sizeof(event))) {
        if (event.eventType==vr::VREvent_Quit) { system->AcknowledgeQuit_Exiting(); return true; }
    }
    return false;
}
static bool nonblack(const std::vector<BYTE>& pixels) {
    for (size_t i=0;i+2<pixels.size();i+=128) if (pixels[i]||pixels[i+1]||pixels[i+2]) return true;
    return false;
}
static bool same_print(const std::vector<BYTE>& a,const std::vector<BYTE>& b) {
    if (a.size()!=b.size() || a.empty()) return false;
    for (size_t i=0;i<a.size();++i) if (std::abs(int(a[i])-int(b[i]))>2) return false;
    return true;
}
// Side-by-side bitrate, about 0.18 bits per pixel: 18 Mbit/s at 1280 px per eye and 30 fps, 45 at 2048.
static UINT sbs_bitrate(UINT width,UINT height,UINT fps) {
    return static_cast<UINT>(std::clamp(double(width)*height*fps*0.18,16e6,100e6));
}
static std::filesystem::path trial_file(DWORD process,const wchar_t* kind) {
    return std::filesystem::temp_directory_path()/(L"wuwa-recorder-trial-"+std::to_wstring(process)+kind);
}
// WUWA_RECORDER_PICTURE=memory: the older path, for a comparison or a card that turns out to need it.
static bool memory_asked() {
    wchar_t choice[16]{}; return GetEnvironmentVariableW(L"WUWA_RECORDER_PICTURE",choice,16) && std::wstring_view(choice)==L"memory";
}
static ComPtr<ID3D11ShaderResourceView> numbered_eye(ID3D11Device* device,int number) {
    constexpr int side=64; const auto eye=numbered_pixels(number,side);
    D3D11_TEXTURE2D_DESC d{}; d.Width=d.Height=side; d.MipLevels=d.ArraySize=1; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{eye.data(),side*4,0}; ComPtr<ID3D11Texture2D> texture; ComPtr<ID3D11ShaderResourceView> view;
    check(device->CreateTexture2D(&d,&data,&texture)); check(device->CreateShaderResourceView(texture.Get(),nullptr,&view)); return view;
}
// The numbers in a video of such pictures (test_pictures.hpp; both eyes side by side, or one), with their times; -1 where
// a colour is off or the eyes differ.
struct Numbered { int number{}; LONGLONG time{}; };
static std::vector<Numbered> read_numbers(const std::filesystem::path& file,UINT width=0,UINT height=0,int eyes=2) {
    ComPtr<IMFSourceReader> reader; check(MFCreateSourceReaderFromURL(file.c_str(),nullptr,&reader));
    ComPtr<IMFMediaType> want; check(MFCreateMediaType(&want)); check(want->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)); check(want->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12));
    const auto stream=DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM); check(reader->SetCurrentMediaType(stream,nullptr,want.Get()));
    std::vector<Numbered> found; DWORD flags{};
    while (!(flags&MF_SOURCE_READERF_ENDOFSTREAM)) {
        ComPtr<IMFSample> sample; LONGLONG time{}; check(reader->ReadSample(stream,0,nullptr,&flags,&time,&sample)); if (!sample) continue;
        // The stored size can be larger than the picture (whole blocks of 16 lines).
        ComPtr<IMFMediaType> have; check(reader->GetCurrentMediaType(stream,&have)); UINT stored_width{},stored_height{}; check(MFGetAttributeSize(have.Get(),MF_MT_FRAME_SIZE,&stored_width,&stored_height));
        ComPtr<IMFMediaBuffer> buffer; check(sample->ConvertToContiguousBuffer(&buffer)); BYTE* first{}; DWORD length{}; check(buffer->Lock(&first,nullptr,&length));
        const size_t pitch=length/(size_t(stored_height)*3/2); int numbers[2]{}; if (!width) { width=stored_width; height=stored_height; }
        if (pitch<width || stored_height<height) { buffer->Unlock(); throw std::runtime_error("the trial video has another size"); }
        for (int eye=0;eye<eyes;++eye) for (int part=0;part<4;++part) {
            const UINT x=(eye*width/2+width/(4*eyes)+UINT(part%2)*width/(2*eyes))&~1u, y=(height/4+UINT(part/2)*height/2)&~1u;
            const BYTE* colour=first+pitch*stored_height+pitch*(y/2)+x; const int seen[3]{first[pitch*y+x],colour[0],colour[1]}; int digit=-1;
            for (int d=0;d<4;++d) {
                const double r=test_colours[d][0]/255.0,g=test_colours[d][1]/255.0,b=test_colours[d][2]/255.0,bright=0.2126*r+0.7152*g+0.0722*b;
                const double expected[3]{16+219*bright,128+224*(b-bright)/1.8556,128+224*(r-bright)/1.5748};
                if (std::abs(seen[0]-expected[0])<=6 && std::abs(seen[1]-expected[1])<=6 && std::abs(seen[2]-expected[2])<=6) digit=d;
            }
            if (digit<0) numbers[eye]=-1000; numbers[eye]+=digit<<(2*part);
        }
        buffer->Unlock(); found.push_back({numbers[0]>=0&&(eyes==1||numbers[0]==numbers[1])?numbers[0]:-1,time});
    }
    return found;
}
// Numbered pictures through the whole way, as fast as the encoder takes them: draw, turn into the encoder's format,
// encode, write a file, read it back. Each must be there in its places (some stay for two) and in its colours.
// Empty: yes; else what is wrong.
static std::string numbered_video_wrong(ID3D11Device* device,ID3D11DeviceContext* context,const std::filesystem::path& file,
                                        UINT width,UINT height,UINT fps,UINT bitrate,int pictures,int seed) {
    struct Gone { std::filesystem::path file; ~Gone() { std::error_code e; std::filesystem::remove(file,e); } } gone{file};
    StereoResize drawn; drawn.open(device,width/2,height); std::vector<int> want;
    {
        Encoder video; video.patience_ms=3000; video.open(file,width,height,fps,bitrate,true,0,device);
        for (int i=0;i<pictures;++i) {
            const int number=(i*77+seed)%256; const auto view=numbered_eye(device,number); drawn.draw(context,view.Get(),view.Get(),false,false);
            Picture picture; if (!drawn.take(context,video,picture,3000)) return "the encoder kept every picture";
            video.add(picture,video.time_of(LONGLONG(want.size())),0); want.insert(want.end(),i%5==2?2:1,number);
        }
        video.finish_pictures(video.time_of(LONGLONG(want.size()))); video.close();
        if (video.skipped) return "the encoder left out "+std::to_string(video.skipped)+" pictures";
    }
    const auto found=read_numbers(file,width,height); std::string wrong; int bad=0;
    if (found.size()!=want.size()) return "the video holds "+std::to_string(found.size())+" of "+std::to_string(want.size())+" pictures";
    for (size_t i=0;i<want.size();++i) if (found[i].number!=want[i] && ++bad<=6) {
        const auto shown=std::find(want.begin(),want.end(),found[i].number);
        wrong+=" "+std::to_string(i)+(found[i].number<0?" other colours":shown==want.end()?" a foreign one":" number "+std::to_string(shown-want.begin()));
    }
    return bad?"the video shows "+std::to_string(bad)+" wrong pictures:"+wrong:"";
}
// Can this card take the pictures without main memory? More of them than there are textures, so that an encoder that
// never finishes one is found out. Empty: yes; else why not.
static std::string card_refuses(ID3D11Device* device,ID3D11DeviceContext* context,UINT width,UINT height,UINT fps,UINT bitrate) {
    if (memory_asked()) return "switched off with WUWA_RECORDER_PICTURE";
    try { return numbered_video_wrong(device,context,trial_file(GetCurrentProcessId(),L".mp4"),width,height,fps,bitrate,int(CardPicture::most_pictures)+4,30); }
    catch (const std::exception& e) { return e.what(); }
}
// The same question asked in a process of its own, so that a driver that crashes or hangs on it costs a moment and not
// the recording. The answer comes back in a small file; no answer in time means no.
static std::string card_trial(const LUID& card,UINT width,UINT height,UINT fps,UINT bitrate,DWORD patience_ms=8000) {
    if (memory_asked()) return "switched off with WUWA_RECORDER_PICTURE";
    try {
        wchar_t self[32768]{}; if (!GetModuleFileNameW(nullptr,self,32768)) return "the recorder does not know its own place";
        std::wstring line=L"\""+std::wstring(self)+L"\" --card-trial "+std::to_wstring(card.HighPart)+L" "+std::to_wstring(card.LowPart);
        for (const UINT value:{width,height,fps,bitrate}) line+=L" "+std::to_wstring(value);
        const HANDLE job=CreateJobObjectW(nullptr,nullptr);  // the helper never outlives this process
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{}; limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,sizeof(limit));
        STARTUPINFOW start{sizeof(start)}; PROCESS_INFORMATION made{};
        if (!CreateProcessW(self,line.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&start,&made)) { CloseHandle(job); return "the trial did not start"; }
        AssignProcessToJobObject(job,made.hProcess); ResumeThread(made.hThread);
        const bool ended=WaitForSingleObject(made.hProcess,patience_ms)==WAIT_OBJECT_0; DWORD code=1;
        if (ended) GetExitCodeProcess(made.hProcess,&code); else { TerminateProcess(made.hProcess,1); WaitForSingleObject(made.hProcess,1000); }
        CloseHandle(made.hThread); CloseHandle(made.hProcess); CloseHandle(job);
        std::string why; { std::ifstream answer(trial_file(made.dwProcessId,L".txt")); std::getline(answer,why); }
        std::error_code ignored; for (const auto* kind:{L".txt",L".mp4"}) std::filesystem::remove(trial_file(made.dwProcessId,kind),ignored);
        if (!ended) return "the trial took longer than "+std::to_string(patience_ms/1000)+" s";
        return code==0?"":why.empty()?"the trial ended with code "+std::to_string(code):why;
    } catch (const std::exception& e) { return e.what(); }
}
// A long recording continues in <name>-part2, -part3 and so on, each its own process. If the part before it had pictures
// of this size and ended well, this one takes them the same way, without another trial run in the gap between them.
// why: as from card_trial, empty for the graphics card.
static bool earlier_part_knows(const std::filesystem::path& out,UINT width,UINT height,std::string& why) {
    try {
        const auto name=out.filename().wstring(); const auto at=name.rfind(L"-part");
        if (at==std::wstring::npos || at+5>=name.size() || name.find_first_not_of(L"0123456789",at+5)!=std::wstring::npos) return false;
        const int part=std::stoi(name.substr(at+5)); if (part<2) return false;
        const auto before=out.parent_path()/(name.substr(0,at)+(part==2?L"":L"-part"+std::to_wstring(part-1)))/L"recording.json";
        std::ifstream file(before); const Json report=Json::parse(file);
        if (report.value("width",0u)!=width || report.value("height",0u)!=height || report.value("status","")!="recorded" || report.value("end_reason","")!="time_limit") return false;
        const auto& picture=report.at("picture"); const bool on_card=picture.value("path","")=="graphics card"; why=on_card?"":picture.value("reason","");
        return on_card || !why.empty();
    } catch (...) { return false; }
}
// The sound part of recording.json. audio_*: the track and what the PC plays; microphone: the voice, when one was asked.
static Json report_sound(bool asked_pc,bool asked_mic,bool opened,Sound& sound) {
    Json report{{"audio",false}};
    if (asked_pc && !sound.pc_on) report["audio_error"]=sound.pc.error;
    if (opened) {
        const double seconds=sound.seconds(), pc_seconds=double(sound.mixer.lanes[0].heard)/sound.mixer.rate;
        std::string source=sound.pc_on?"default output device (everything the PC plays)":"";
        if (sound.mic_on) source+=(source.empty()?"":" and ")+std::string("microphone: ")+sound.mic.name;
        report.update({{"audio",sound.error.empty() && sound.pc.error.empty() && sound.mixer.written>0},
            {"audio_source",source},{"audio_rate",sound.mixer.rate},{"audio_seconds",seconds},
            {"audio_error",!sound.error.empty()?sound.error:sound.pc.error}});
        if (sound.pc_on) report.update({{"audio_device_rate",sound.pc.source_rate},{"audio_silence_seconds",std::max(0.0,seconds-pc_seconds)},
            {"audio_discontinuities",sound.pc.discontinuities}});
        // Separate sound files: each source alone, raw, at the video's timing (empty when they were not asked for).
        Json files=Json::array();
        if (!sound.game_file.empty()) files.push_back(sound.game_file);
        if (!sound.voice_file.empty()) files.push_back(sound.voice_file);
        report["sound_files"]=files;
    }
    if (asked_mic) {
        const auto& lane=sound.mixer.lanes[1];
        Json mic{{"recorded",sound.mic_on && sound.mic.error.empty()},{"name",sound.mic.name},{"error",sound.mic.error},{"volume_percent",sound.volume}};
        if (sound.mic_on) mic.update({{"device_rate",sound.mic.source_rate},{"channels",sound.mic.channels},
            {"seconds",double(lane.heard)/sound.mixer.rate},{"late_seconds",double(lane.late)/sound.mixer.rate},{"peak",lane.peak},
            {"discontinuities",sound.mic.discontinuities},{"file",sound.voice_file}});
        // A microphone that gave only silence is usually muted (a switch on the headset, or Windows privacy settings).
        if (sound.mic_on && lane.peak<1e-4f) mic["note"]="The microphone gave only silence: check that it is not muted.";
        report["microphone"]=mic;
    }
    return report;
}
int wmain(int argc,wchar_t** argv) {
    HMODULE library{}; void(__cdecl* shutdown)(){}; bool initialized=false,media=false,com=false;
    Encoder encoder; Sound sound; Json result; std::filesystem::path out; bool output_created=false;
    try {
        if (argc==2 && std::wstring_view(argv[1])==L"--list-microphones") {
            // For the launcher: the microphones to choose from, as one line of JSON (ASCII; names escaped).
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true;
            std::cout<<Json{{"microphones",list_microphones()}}.dump(-1,' ',true)<<std::endl;
            CoUninitialize(); com=false; return 0;
        }
        if (argc==2 && std::wstring_view(argv[1])==L"--self-test-gpu-memory") {
            // The GPU memory counters on this PC: the first graphics card in use, and this process holding 256 MB on it.
            ComPtr<IDXGIFactory> factory; ComPtr<IDXGIAdapter> adapter; check(CreateDXGIFactory(IID_PPV_ARGS(&factory)));
            check(factory->EnumAdapters(0,&adapter)); DXGI_ADAPTER_DESC card{}; check(adapter->GetDesc(&card));
            ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
            check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
            D3D11_TEXTURE2D_DESC d{}; d.Width=d.Height=8192; d.MipLevels=d.ArraySize=1; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_RENDER_TARGET; ComPtr<ID3D11Texture2D> held; check(device->CreateTexture2D(&d,nullptr,&held));
            ComPtr<ID3D11RenderTargetView> view; check(device->CreateRenderTargetView(held.Get(),nullptr,&view));
            const float clear[4]{}; context->ClearRenderTargetView(view.Get(),clear); context->Flush();
            GpuMemory memory; memory.open(card.AdapterLuid,GetCurrentProcessId());
            double all=-1,mine=-1; bool got=false;
            for (int i=0;i<20 && !(got && mine>=200);++i) { Sleep(250); got=memory.read(all,mine); }
            if (!got || all<mine || mine<200) throw std::runtime_error("GPU memory counters read "+std::to_string(all)+" MB in use, "+std::to_string(mine)+" MB for this process");
            std::wcout<<L"GPU memory: "<<card.Description<<L", "<<std::lround(card.DedicatedVideoMemory/1048576.0)<<L" MB; "
                      <<std::lround(all)<<L" MB in use, "<<std::lround(mine)<<L" MB of it this process (256 MB texture).\n";
            return 0;
        }
        if (argc==2 && std::wstring_view(argv[1])==L"--self-test-mixer") {
            // Synthetic lanes, no devices: placement by time, a packet before the start, a late one, a gap, the
            // microphone's gain, the soft limit, and each source's own file (raw, no gain).
            Mixer m; m.rate=48000; m.lanes[1].gain=2.0f; std::vector<int16_t> track,alone,game;
            m.out=[&](const int16_t* f,size_t n,uint64_t first) {
                if (first*2!=track.size()) throw std::runtime_error("Mixer skipped or repeated track frames");
                track.insert(track.end(),f,f+n*2);
            };
            m.voice=[&](const int16_t* f,size_t n) { alone.insert(alone.end(),f,f+n); };
            m.game=[&](const int16_t* f,size_t n) { game.insert(game.end(),f,f+n*2); };
            const std::vector<float> played(4800*2,0.25f),voice(480*2,0.1f),loud(480*2,0.8f);
            m.place(0,-2400,played.data(),4800);  // half of it before the start: frames 0..2399
            m.place(1,1000,voice.data(),480);   // 1000..1479
            m.mix_until(1200);
            m.place(1,1100,voice.data(),480);   // 1100..1199 too late, 1200..1579 placed
            m.place(0,9600,loud.data(),480); m.place(1,9600,loud.data(),480);  // after a silent gap; 0.8 + 2 x 0.8
            m.mix_until(12000);
            const auto at=[&](size_t frame) { return int(track[frame*2]); };
            const auto about=[](int value,double want) { return std::abs(value-want*32767)<=2; };
            if (track.size()!=12000*2 || alone.size()!=12000 || game.size()!=12000*2) throw std::runtime_error("Mixer track has the wrong length");
            if (!about(at(0),0.25) || !about(at(999),0.25) || !about(at(1000),0.45) || !about(at(1500),0.45) || !about(at(1700),0.25) || at(3000)!=0)
                throw std::runtime_error("Mixer placed a lane at the wrong time or level");
            if (m.lanes[1].late!=100 || at(9700)<=int(0.9*32767) || at(9700)>32767 || track[9700*2+1]!=track[9700*2])
                throw std::runtime_error("Mixer late count, soft limit or sides are wrong");
            if (!about(alone[1000],0.1) || !about(alone[9700],0.8) || alone[3000]!=0) throw std::runtime_error("Microphone file is not the raw voice");
            if (!about(game[0],0.25) || !about(game[1000*2],0.25) || game[3000*2]!=0 || !about(game[9700*2],0.8) || !about(game[9700*2+1],0.8))
                throw std::runtime_error("Game file is not the game sound alone");
            std::cout<<"Mixer: lanes placed by time, early and late packets cut, silent gap, gain, soft limit ("<<at(9700)
                <<"), raw game and microphone files; no devices.\n"; return 0;
        }
        if ((argc==2 || argc==3) && std::wstring_view(argv[1]).starts_with(L"--self-test-sound=")) {
            // Real devices, no VR: 2 s of what the PC plays and the chosen microphone ("default", an ID, or "none")
            // into a small black video, with each source's own file beside it when a path is given.
            const std::wstring choice{std::wstring_view(argv[1]).substr(18)};
            const std::filesystem::path video=argc==3?std::filesystem::path(argv[2]):std::filesystem::path{};
            auto beside=video,game_beside=video;
            if (!video.empty()) {
                beside.replace_filename(video.stem().wstring()+L"-microphone.wav");
                game_beside.replace_filename(video.stem().wstring()+L"-game.wav");
            }
            if (!video.empty() && (std::filesystem::exists(video) || std::filesystem::exists(beside) || std::filesystem::exists(game_beside)))
                throw std::runtime_error("Self-test output exists");
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            const bool asked_mic=choice!=L"none";
            const bool opened=sound.open(true,asked_mic?choice:std::wstring{},100);
            if (!opened) throw std::runtime_error("No sound source opened: "+sound.pc.error+" / "+sound.mic.error);
            constexpr UINT fps=30;
            std::vector<BYTE> black(320*240*4,0);
            if (!video.empty()) encoder.open(video,320,240,fps,2000000,true,sound.mixer.rate);
            const auto start=std::chrono::steady_clock::now();
            if (video.empty()) sound.begin([](const int16_t*,size_t,uint64_t) {},qpc_100ns());
            else sound.begin(encoder,qpc_100ns(),game_beside,beside);
            for (UINT frame=0;frame<fps*2;++frame) {
                if (!video.empty()) encoder.add(black,LONGLONG(frame)*10000000/fps,10000000/fps);
                std::this_thread::sleep_until(start+std::chrono::milliseconds((frame+1)*1000/fps));
            }
            sound.finish(); if (!video.empty()) encoder.close();
            MFShutdown(); media=false;
            const auto report=report_sound(true,asked_mic,opened,sound);
            std::cout<<report.dump(-1,' ',true)<<std::endl;
            CoUninitialize(); com=false;
            if (!sound.error.empty() || sound.seconds()<1.9) throw std::runtime_error("Sound track short or failed: "+sound.error);
            if (asked_mic && (!sound.mic_on || !sound.mic.error.empty() || double(sound.mixer.lanes[1].heard)/sound.mixer.rate<1.5))
                throw std::runtime_error("Microphone short or failed: "+sound.mic.error);
            return 0;
        }
        if ((argc==2 || argc==3) && std::wstring_view(argv[1])==L"--self-test-showcase") {
            if (argc==3 && std::filesystem::exists(argv[2])) throw std::runtime_error("Self-test output exists");
            // Synthetic eye: four quadrants. A centred view keeps each quadrant in place, a turned view turns the
            // picture, an unchanged eye keeps its fingerprint, and a quick head turn stays inside the margin.
            ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context;
            check(CardPicture::make_device(nullptr,&test_device,&test_context));
            std::vector<BYTE> eye_pixels(640*640*4);
            for (int y=0;y<640;++y) for (int x=0;x<640;++x) {
                const auto i=(y*640+x)*4; eye_pixels[i]=x>=320?255:0; eye_pixels[i+1]=y>=320?255:0; eye_pixels[i+2]=64; eye_pixels[i+3]=255;
            }
            D3D11_TEXTURE2D_DESC d{}; d.Width=d.Height=640; d.MipLevels=d.ArraySize=1; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{eye_pixels.data(),640*4,0};
            ComPtr<ID3D11Texture2D> tex; ComPtr<ID3D11ShaderResourceView> view;
            check(test_device->CreateTexture2D(&d,&data,&tex)); check(test_device->CreateShaderResourceView(tex.Get(),nullptr,&view));
            ShowcaseCrop crop; crop.open(test_device.Get(),320,180);
            {
                // An eye like the lighthouse headset of test 18: 49 degrees outwards, 40 inwards, 38 up, 50 down.
                // OpenVR order: left, right, "top" (the downward tangent), "bottom" (the upward one).
                const float l=-1.157f,r=0.829f,down=-1.215f,up=0.788f;
                const auto f=showcase_frame(l,r,down,up,0.12);
                const double across=std::atan(f.half_width-f.centre_x)+std::atan(f.half_width+f.centre_x);
                if (across<1.25 || f.centre_x>=0 || std::abs(f.centre_y)>1e-9 || f.half_height>std::tan(std::atan(up)-0.12))
                    throw std::runtime_error("Showcase crop of an asymmetric eye is narrow, centred or outside the eye");
                // The axis lies at row up/(up-down) of the eye; a marker there must land where the crop puts the axis.
                std::vector<BYTE> marked(640*640*4);
                const int axis_row=int(640.0*up/(up-down)), axis_col=int(640.0*-l/(r-l));
                for (int y=0;y<640;++y) for (int x=0;x<640;++x) {
                    const auto i=(y*640+x)*4; marked[i]=std::abs(x-axis_col)<12&&std::abs(y-axis_row)<12?255:0; marked[i+3]=255;
                }
                D3D11_TEXTURE2D_DESC md{}; md.Width=md.Height=640; md.MipLevels=md.ArraySize=1; md.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
                md.SampleDesc.Count=1; md.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA mdata{marked.data(),640*4,0};
                ComPtr<ID3D11Texture2D> mtex; ComPtr<ID3D11ShaderResourceView> mview;
                check(test_device->CreateTexture2D(&md,&mdata,&mtex)); check(test_device->CreateShaderResourceView(mtex.Get(),nullptr,&mview));
                ShowcaseCrop::Constants on_axis{{l,r,down,up},{0.02f,0.01125f,0,0}}; qrows(Quat{},on_axis.rows);
                std::vector<BYTE> seen; crop.read(test_context.Get(),mview.Get(),false,on_axis,seen);
                if (seen[(90*320+160)*4]<200) throw std::runtime_error("Showcase view of an asymmetric eye is off the optical axis");
                // The full crop shows the axis at its own spot: right of centre (the window leans outwards), mid-height.
                ShowcaseCrop::Constants full{{l,r,down,up},{float(f.half_width),float(f.half_height),float(f.centre_x),float(f.centre_y)}};
                qrows(Quat{},full.rows); crop.read(test_context.Get(),mview.Get(),false,full,seen);
                const int col=int(std::lround(160+160*(-f.centre_x)/f.half_width));
                if (seen[(90*320+col)*4]<200 || seen[(90*320+160)*4]>8) throw std::runtime_error("Off-axis showcase crop lost the optical axis");
                // Looking 12 degrees lower puts the axis above the middle of the picture, at its own row.
                const auto low=showcase_frame(l,r,down,up,0.12,showcase_default_pitch);
                if (std::abs(low.centre_y-std::tan(showcase_default_pitch))>1e-9) throw std::runtime_error("Showcase pitch was not applied");
                ShowcaseCrop::Constants lowered{{l,r,down,up},{float(low.half_width),float(low.half_height),float(low.centre_x),float(low.centre_y)}};
                qrows(Quat{},lowered.rows); crop.read(test_context.Get(),mview.Get(),false,lowered,seen);
                const int row=int(std::lround(90*(1+low.centre_y/low.half_height)));
                if (row>=80 || seen[(row*320+col)*4]<200) throw std::runtime_error("Lowered showcase crop put the axis in the wrong place");
            }
            const auto frame=showcase_frame(-1,1,-1,1,0.12);
            ShowcaseCrop::Constants c{{-1,1,-1,1},{float(frame.half_width),float(frame.half_height),0,0}};
            qrows(Quat{},c.rows);
            std::vector<BYTE> out; crop.read(test_context.Get(),view.Get(),false,c,out);
            auto at=[&](int x,int y,int ch) { return int(out[(y*320+x)*4+ch]); };
            if (at(40,20,0)>8 || at(40,20,1)>8 || at(280,160,0)<247 || at(280,160,1)<247 || at(288,63,0)<247)
                throw std::runtime_error("Centred showcase view moved or flipped the eye image");
            const double half=std::acos(-1.0)/4;  // a quarter turn about the view axis
            qrows(Quat{std::cos(half),0,0,std::sin(half)},c.rows);
            crop.read(test_context.Get(),view.Get(),false,c,out);
            if (at(288,63,0)>8 || at(288,63,1)>8) throw std::runtime_error("Turned showcase view did not turn the picture");
            std::vector<BYTE> a,b2; crop.fingerprint(test_context.Get(),view.Get(),false,a); crop.fingerprint(test_context.Get(),view.Get(),false,b2);
            if (!same_print(a,b2)) throw std::runtime_error("Unchanged eye gave a different fingerprint");
            b2[100]^=0x80; if (same_print(a,b2)) throw std::runtime_error("Changed eye gave the same fingerprint");
            Steady steady; double worst=0;
            for (int i=0;i<400;++i) {
                const double now=i/30.0, yaw=1.2*now;  // a quick 1.2 rad/s turn at a 30 fps game
                worst=std::max(worst,qangle(Quat{},steady.update(Quat{std::cos(yaw/2),0,std::sin(yaw/2),0},now,0.35,0.10)));
            }
            if (worst>=0.10 || worst<0.06) throw std::runtime_error("Steady lag left the eased margin");
            {
                // The one-eye video: the whole eye in place, each quadrant where it was (no crop, flip or turn).
                ShowcaseCrop whole; whole.open(test_device.Get(),320,320);
                std::vector<BYTE> w; whole.whole(test_context.Get(),view.Get(),false,w);
                auto px=[&](int x,int y,int ch) { return int(w[(y*320+x)*4+ch]); };
                if (px(40,40,0)>8 || px(40,40,1)>8 || px(280,40,0)<247 || px(280,40,1)>8 || px(40,280,0)>8 || px(40,280,1)<247
                    || px(280,280,0)<247 || px(280,280,1)<247 || std::abs(px(160,20,2)-64)>3)
                    throw std::runtime_error("One-eye view moved, cropped or flipped the eye image");
            }
            if (argc==3) {
                // The largest showcase video, with frames at uneven game times (25 and 41 ms apart).
                check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
                ShowcaseCrop big; big.open(test_device.Get(),2560,1440); qrows(Quat{},c.rows);
                const auto why=card_refuses(test_device.Get(),test_context.Get(),2560,1440,60,40000000);
                encoder.open(argv[2],2560,1440,60,40000000,true,0,why.empty()?test_device.Get():nullptr);
                std::cout<<"Showcase pictures "<<(why.empty()?"stay on the graphics card":"go through main memory: "+why)<<"\n";
                LONGLONG at_time=0;
                for (int i=0;i<60;++i) {
                    const LONGLONG step=(i%2?410000:250000); Picture picture; big.draw_crop(test_context.Get(),view.Get(),false,c);
                    if (!big.take(test_context.Get(),encoder,picture)) throw std::runtime_error("The encoder kept every picture");
                    encoder.add(picture,at_time,step); at_time+=step;
                }
                encoder.finish_pictures(0); encoder.close(); encoder.release(); MFShutdown(); media=false; CoUninitialize(); com=false;
                std::cout<<"Showcase encoder: 60 frames, 2560x1440, 40 Mbps, uneven frame times ("<<at_time/10000<<" ms).\n";
            }
            std::cout<<"Synthetic showcase view: asymmetric eye, centred, turned, fingerprint, steady and one-eye checks passed; no game/VR access.\n"; return 0;
        }
        if (argc==8 && std::wstring_view(argv[1])==L"--card-trial") {  // card_trial's helper: see there
            std::string why="the card is gone"; const long high=std::stol(argv[2]); const unsigned long low=std::stoul(argv[3]);
            wchar_t act[16]{}; GetEnvironmentVariableW(L"WUWA_RECORDER_TRIAL",act,16);  // for the self-test: a driver that misbehaves
            if (std::wstring_view(act)==L"crash") TerminateProcess(GetCurrentProcess(),0xC0000005); if (std::wstring_view(act)==L"hang") Sleep(60000);
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            ComPtr<IDXGIFactory> factory; ComPtr<IDXGIAdapter> adapter; check(CreateDXGIFactory(IID_PPV_ARGS(&factory)));
            for (UINT i=0;factory->EnumAdapters(i,&adapter)==S_OK;++i) {
                DXGI_ADAPTER_DESC d{}; check(adapter->GetDesc(&d)); if (d.AdapterLuid.HighPart!=high || d.AdapterLuid.LowPart!=low) continue;
                ComPtr<ID3D11Device> trial_device; ComPtr<ID3D11DeviceContext> trial_context;
                why=FAILED(CardPicture::make_device(adapter.Get(),&trial_device,&trial_context))?"no video device":card_refuses(trial_device.Get(),trial_context.Get(),std::stoul(argv[4]),std::stoul(argv[5]),std::stoul(argv[6]),std::stoul(argv[7])); break;
            }
            std::ofstream(trial_file(GetCurrentProcessId(),L".txt"))<<why<<'\n'; std::cout.flush();
            TerminateProcess(GetCurrentProcess(),why.empty()?0:1);  // the answer stands; nothing of the driver's is asked to tidy up
        }
        if (argc==4 && std::wstring_view(argv[1])==L"--read-numbers") {  // for dev/test-recorder-loop.py: a video, 1 or 2 eyes
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true; Json list=Json::array();
            for (const auto& n:read_numbers(argv[2],0,0,std::stoi(argv[3]))) list.push_back({n.number,double(n.time)/10000});
            std::cout<<list.dump()<<std::endl; MFShutdown(); media=false; CoUninitialize(); com=false; return 0;
        }
        if (argc==2 && std::wstring_view(argv[1])==L"--self-test-card") {
            // Can this PC keep the pictures on the graphics card? The same trial every recording starts with, at the
            // largest and smallest sizes, timed. Fails when it cannot, with the reason a recording would report.
            ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context;
            check(CardPicture::make_device(nullptr,&test_device,&test_context));
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true; bool all=true;
            for (const auto& [w,h]:{std::pair{4096u,2048u},{3840u,2160u},{2560u,1440u},{1920u,1080u},{1440u,720u},{720u,720u}}) {
                const auto begin=std::chrono::steady_clock::now(); const auto why=card_refuses(test_device.Get(),test_context.Get(),w,h,30,sbs_bitrate(w,h,30));
                std::cout<<w<<"x"<<h<<": "<<(why.empty()?"stays on the card":why)<<" ("<<std::lround(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count())<<" ms)\n";
                all&=why.empty();
            }
            // The trial as a recording runs it, in its own process; and drivers that crash or hang on it.
            ComPtr<IDXGIDevice> dxgi; ComPtr<IDXGIAdapter> adapter; DXGI_ADAPTER_DESC d{}; check(test_device.As(&dxgi)); check(dxgi->GetAdapter(&adapter)); check(adapter->GetDesc(&d));
            for (const auto* act:{L"",L"crash",L"hang"}) {
                SetEnvironmentVariableW(L"WUWA_RECORDER_TRIAL",*act?act:nullptr); const auto begin=std::chrono::steady_clock::now(); const auto why=card_trial(d.AdapterLuid,4096,2048,30,45000000,*act==L'h'?1500:8000);
                std::cout<<"Trial in its own process"<<(*act==L'c'?", crashing":*act==L'h'?", hanging":"")<<": "<<(why.empty()?"stays on the card":why)<<" ("<<std::lround(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count())<<" ms)\n";
                if (why.empty()!=(*act==0)) throw std::runtime_error("The trial in its own process gave the wrong answer");
            }
            SetEnvironmentVariableW(L"WUWA_RECORDER_TRIAL",nullptr);
            {
                // An encoder that gives nothing back: the pool runs out, says so in time, and works again afterwards.
                CardPicture full; full.open(test_device.Get(),640,480); StereoResize resize; resize.open(test_device.Get(),320,480); const auto view=numbered_eye(test_device.Get(),1);
                resize.draw(test_context.Get(),view.Get(),view.Get(),false,false); std::vector<CardPicture::Held> kept;
                while (kept.size()<100) { auto sample=full.make(resize.shown.Get(),50); if (!sample) break; kept.push_back(sample); }
                if (kept.size()!=CardPicture::most_pictures || full.waited!=1 || full.again(kept[0],50)) throw std::runtime_error("A full pool was not noticed");
                kept.pop_back(); if (!full.again(kept[0],50)) throw std::runtime_error("The pool stayed empty after a picture came back");
            }
            {
                // An encoder that drops pictures never counts them; its time still says that it is past them.
                CardPicture dropping; dropping.open(test_device.Get(),640,480); StereoResize resize; resize.open(test_device.Get(),320,480); LONGLONG now=0; dropping.finished=[&] { return CardPicture::Finished{0,now-4}; };
                const auto view=numbered_eye(test_device.Get(),1); resize.draw(test_context.Get(),view.Get(),view.Get(),false,false);
                for (;now<40;++now) { auto picture=dropping.make(resize.shown.Get(),50); if (!picture) throw std::runtime_error("Dropped pictures used up the pool"); dropping.given(picture,now); }
            }
            // A following part trusts the one before it, and nothing else.
            const auto folder=std::filesystem::temp_directory_path()/(L"wuwa-recorder-parts-"+std::to_wstring(GetCurrentProcessId())); std::filesystem::create_directories(folder/L"a"); std::filesystem::create_directories(folder/L"a-part2");
            std::string why; const auto earlier_part_on_card=[&](const std::filesystem::path& part,UINT w,UINT h) { return earlier_part_knows(part,w,h,why) && why.empty(); };
            const auto report=[&](const wchar_t* part,const char* path,const char* reason) { std::ofstream(folder/part/L"recording.json")<<Json{{"status","recorded"},{"end_reason",reason},{"width",4096},{"height",2048},{"picture",{{"path",path},{"reason",std::string_view(path)=="main memory"?"slow driver":""}}}}.dump(); };
            report(L"a","graphics card","time_limit"); report(L"a-part2","main memory","time_limit");
            const bool parts=earlier_part_on_card(folder/L"a-part2",4096,2048) && !earlier_part_on_card(folder/L"a-part3",4096,2048) && !earlier_part_on_card(folder/L"a-part2",2560,1280)
                && !earlier_part_on_card(folder/L"a",4096,2048) && !earlier_part_on_card(folder/L"b-part2",4096,2048) && !earlier_part_on_card(folder/L"a-partx",4096,2048);
            const bool memory_too=earlier_part_knows(folder/L"a-part3",4096,2048,why) && why=="slow driver";
            report(L"a","graphics card","recorder_stalled"); const bool careful=memory_too && !earlier_part_on_card(folder/L"a-part2",4096,2048);
            std::error_code ignored; std::filesystem::remove_all(folder,ignored);
            if (!parts || !careful) throw std::runtime_error("A following part trusted the wrong recording");
            MFShutdown(); media=false; CoUninitialize(); com=false; return all?0:1;
        }
        if ((argc==3 || argc==4) && std::wstring_view(argv[1])==L"--self-test-order") {
            // Many short videos, pictures as fast as the encoder takes them: every picture must be the right one. Before
            // CardPicture kept its textures until they were finished, about one video in fifteen had wrong ones.
            const std::filesystem::path folder=argv[2]; const int rounds=argc==4?std::stoi(argv[3]):16; if (std::filesystem::exists(folder)) throw std::runtime_error("Self-test output exists"); std::filesystem::create_directories(folder);
            ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context; check(CardPicture::make_device(nullptr,&test_device,&test_context));
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true; int wrong=0;
            for (int round=0;round<rounds;++round) {
                const auto [w,h]=round%4==3?std::pair{4096u,2048u}:round%4==1?std::pair{1920u,1080u}:std::pair{1280u,720u};
                const auto why=numbered_video_wrong(test_device.Get(),test_context.Get(),folder/(std::to_string(round)+".mp4"),w,h,30,sbs_bitrate(w,h,30),w>4000?40:90,round*13);
                if (!why.empty()) { ++wrong; std::cout<<w<<"x"<<h<<" round "<<round<<": "<<why<<"\n"; }
            }
            std::cout<<rounds<<" videos made as fast as possible, "<<wrong<<" with a wrong picture\n";
            MFShutdown(); media=false; CoUninitialize(); com=false; return wrong?1:0;
        }
        if (argc==3 && std::wstring_view(argv[1])==L"--self-test-times") {
            // The card path fills the video's even places itself; the older path left that to Media Foundation. The same
            // numbered pictures at the same uneven times through both must give the same video: a side-by-side loop's
            // small delays, a game at its own pace. With more pictures than places the two may choose neighbours.
            // Two things the card path does better: a pause shows the picture before it (the older path shows the one
            // after it), and a late start keeps its time (the older path begins at the first picture).
            const std::filesystem::path folder=argv[2]; if (std::filesystem::exists(folder)) throw std::runtime_error("Self-test output exists"); std::filesystem::create_directories(folder);
            ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context; check(CardPicture::make_device(nullptr,&test_device,&test_context));
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            struct Case { const char* name; UINT fps; std::vector<double> ms; }; std::vector<Case> cases{{"loop",30,{}},{"game",60,{}},{"pause",30,{}},{"fast",30,{}},{"late",30,{}}};
            for (int i=0;i<40;++i) {
                cases[0].ms.push_back(i*1000.0/30+(i*7%11)*0.9); cases[1].ms.push_back(i*33+(i%2?-8:0)+(i%7)*1.3);
                cases[2].ms.push_back(i*1000.0/30+2+(i>=20?1500:0)); cases[3].ms.push_back(i*21.0+1); cases[4].ms.push_back(120+i*1000.0/30);
            }
            StereoResize resize; resize.open(test_device.Get(),640,720); bool same=true; encoder.patience_ms=3000;
            for (const auto& c:cases) {
                std::vector<Numbered> seen[2];
                for (int way=0;way<2;++way) {
                    const auto file=folder/(std::string(c.name)+(way?"-card.mp4":"-memory.mp4")); encoder.open(file,1280,720,c.fps,8000000,true,0,way?test_device.Get():nullptr);
                    const auto ticks=[](double ms) { return LONGLONG(ms*10000); };
                    for (size_t i=0;i<c.ms.size();++i) {
                        const auto view=numbered_eye(test_device.Get(),int(i)); resize.draw(test_context.Get(),view.Get(),view.Get(),false,false); Picture picture;
                        if (!resize.take(test_context.Get(),encoder,picture,1000)) throw std::runtime_error("The encoder kept every picture");
                        const LONGLONG at=ticks(c.ms[i]), next=i+1<c.ms.size()?ticks(c.ms[i+1]):at+10000000/c.fps; encoder.add(picture,at,c.fps==60?next-at:10000000/c.fps);
                    }
                    encoder.finish_pictures(ticks(c.ms.back())+10000000/c.fps); encoder.close(); encoder.release(); seen[way]=read_numbers(file,1280,720);
                }
                const std::string name=c.name; std::cout<<name<<" at "<<c.fps<<": "; const size_t late=name=="late"?size_t(std::lround(c.ms[0]*c.fps/1000)):0;
                bool equal=seen[0].size()+late==seen[1].size(); std::cout<<seen[0].size()<<" and "<<seen[1].size()<<" pictures;";
                for (size_t i=0;equal && i<seen[1].size();++i) {
                    int want=seen[0][i<late?0:i-late].number; if (name=="pause" && i>=20 && i<65) want=19;
                    // A picture within a tenth of a place of the edge between two may go to either.
                    const double at=c.ms[std::clamp(std::max(want,seen[1][i].number),0,39)]*c.fps/1000; const bool edge=std::abs(at-std::floor(at)-0.5)<0.1;
                    if (std::abs(want-seen[1][i].number)>(name=="fast" || edge?1:0) || seen[1][i].number<0 || std::abs(seen[1][i].time-LONGLONG(i)*10000000/c.fps)>=20000) {
                        equal=false; std::cout<<" place "<<i<<" at "<<seen[1][i].time/10000<<" ms shows "<<seen[1][i].number<<" instead of "<<want<<';';
                    }
                }
                std::cout<<(equal?" as expected\n":" WRONG\n"); same&=equal;
            }
            MFShutdown(); media=false; CoUninitialize(); com=false; return same?0:1;
        }
        if ((argc==3 || argc==4) && std::wstring_view(argv[1])==L"--self-test-large") {
            // The largest side-by-side video, 2048 px per eye (4096x2048, the H.264 width limit), with a sound
            // track: 3 s through the GPU resize and encoder with a 440 Hz tone written in 10 ms packets, timing
            // each frame. With an output device, a second short file runs the real loopback thread for 1.2 s.
            // With a number of seconds: that long at a recording's own pace, from eyes as large as SteamVR's mirror, to
            // see what it costs a game running beside it. WUWA_RECORDER_PICTURE=memory takes the older path.
            const UINT paced=argc==4?std::clamp(std::stoul(argv[3]),1ul,60ul):0;
            const std::filesystem::path video=argv[1+1];
            auto beside=video; beside.replace_filename(video.stem().wstring()+L"-loopback.mp4");
            if (std::filesystem::exists(video) || std::filesystem::exists(beside)) throw std::runtime_error("Self-test output exists");
            ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context;
            check(CardPicture::make_device(nullptr,&test_device,&test_context));
            constexpr UINT size=2048; const UINT side=paced?3680:2048;
            std::vector<BYTE> eye_pixels(size_t(side)*side*4);
            for (UINT y=0;y<side;++y) for (UINT x=0;x<side;++x) {
                const auto i=(size_t(y)*side+x)*4; eye_pixels[i]=BYTE(x*255/side); eye_pixels[i+1]=BYTE(y*255/side); eye_pixels[i+2]=(x/64+y/64)%2?200:40; eye_pixels[i+3]=255;
            }
            D3D11_TEXTURE2D_DESC d{}; d.Width=d.Height=side; d.MipLevels=d.ArraySize=1; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{eye_pixels.data(),side*4,0};
            ComPtr<ID3D11Texture2D> tex,tex2; ComPtr<ID3D11ShaderResourceView> view,view2;
            check(test_device->CreateTexture2D(&d,&data,&tex)); check(test_device->CreateShaderResourceView(tex.Get(),nullptr,&view));
            if (paced) { std::rotate(eye_pixels.begin(),eye_pixels.begin()+ptrdiff_t(side)*4*96,eye_pixels.end());  // a second picture, so that the encoder has work
                check(test_device->CreateTexture2D(&d,&data,&tex2)); check(test_device->CreateShaderResourceView(tex2.Get(),nullptr,&view2)); } else view2=view;
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            const bool device_sound=!paced && sound.open(true);
            const UINT rate=device_sound?sound.mixer.rate:48000u, fps=30;
            StereoResize resize; resize.open(test_device.Get(),size,size);
            const auto why=card_refuses(test_device.Get(),test_context.Get(),size*2,size,fps,sbs_bitrate(size*2,size,fps));
            encoder.open(video,size*2,size,fps,sbs_bitrate(size*2,size,fps),true,rate,why.empty()?test_device.Get():nullptr);
            Picture picture; UINT left_out=0; const UINT frames=paced?paced*fps:fps*3; const auto start=std::chrono::steady_clock::now(); std::vector<int16_t> tone(size_t(rate/100)*2);
            double worst=0,total=0; uint64_t tone_frames=0;
            for (UINT frame=0;frame<frames;++frame) {
                if (paced) std::this_thread::sleep_until(start+std::chrono::milliseconds(frame*1000/fps));
                const auto begin=std::chrono::steady_clock::now(); auto* shown=frame%2?view2.Get():view.Get();
                resize.draw(test_context.Get(),shown,shown,false,false);
                if (resize.take(test_context.Get(),encoder,picture)) encoder.add(picture,LONGLONG(frame)*10000000/fps,10000000/fps); else ++left_out;
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
                worst=std::max(worst,ms); total+=ms;
                while (tone_frames*fps<uint64_t(frame+1)*rate) {
                    for (size_t i=0;i<tone.size()/2;++i) tone[i*2]=tone[i*2+1]=int16_t(8000*std::sin(2*std::acos(-1.0)*440*double(tone_frames+i)/rate));
                    encoder.add_sound(tone.data(),tone.size()/2,LONGLONG(tone_frames*10000000/rate),LONGLONG(tone.size()/2*10000000/rate));
                    tone_frames+=tone.size()/2;
                }
            }
            encoder.close();
            if (left_out) throw std::runtime_error("The encoder left out "+std::to_string(left_out)+" pictures");
            std::cout<<"Large side by side: "<<frames<<" frames, "<<size*2<<"x"<<size<<" at "<<sbs_bitrate(size*2,size,fps)/1000000
                <<" Mbit/s, "<<tone_frames<<" sound frames at "<<rate<<" Hz; resize+encode "<<total/frames<<" ms per frame (worst "<<worst<<" ms); pictures "
                <<(why.empty()?"stayed on the graphics card":"went through main memory: "+why)<<(encoder.card?", waited "+std::to_string(encoder.card->waited):"")<<".\n";
            if (device_sound) {
                Encoder probe; probe.open(beside,320,240,fps,2000000,true,sound.mixer.rate);
                std::vector<BYTE> black(320*240*4,0);
                const auto start=std::chrono::steady_clock::now(); sound.begin(probe,qpc_100ns());
                for (UINT frame=0;frame<fps*6/5;++frame) {
                    probe.add(black,LONGLONG(frame)*10000000/fps,10000000/fps);
                    std::this_thread::sleep_until(start+std::chrono::milliseconds((frame+1)*1000/fps));
                }
                sound.finish(); probe.close();
                const double seconds=sound.seconds(), heard=double(sound.mixer.lanes[0].heard)/sound.mixer.rate;
                if (!sound.error.empty() || !sound.pc.error.empty() || seconds<1.1)
                    throw std::runtime_error("Loopback sound track short or failed: "+sound.error+sound.pc.error);
                std::cout<<"Loopback: "<<sound.pc.source_rate<<" Hz, "<<sound.pc.channels<<" channels, "<<(sound.pc.floats?"float":"PCM")<<"; "
                    <<seconds<<" s written, "<<std::max(0.0,seconds-heard)<<" s of it silence.\n";
            } else std::cout<<"Loopback: no output device to open ("<<sound.pc.error<<"); the recorder would save the picture alone.\n";
            MFShutdown(); media=false; CoUninitialize(); com=false; return 0;
        }
        if (argc==3 && (std::wstring_view(argv[1])==L"--self-test-writer" || std::wstring_view(argv[1])==L"--self-test-stall-child")) {
            // Children of --self-test-kill / --self-test-stall: 640x480 at 30 fps with a 440 Hz tone, in real time.
            // The writer runs until it is killed; the stall child writes 1.5 s, then blocks like a stuck capture call.
            // Pictures stay on the card, or go through main memory with WUWA_RECORDER_PICTURE=memory. With
            // WUWA_RECORDER_TRIAL=locked the stuck call also keeps the graphics device to itself.
            const bool stall=std::wstring_view(argv[1])==L"--self-test-stall-child";
            out=argv[2];
            const auto video=stall?out/L"clean-sbs.mp4":out;
            if (stall) std::filesystem::create_directories(out);
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            constexpr UINT fps=30, rate=48000;
            wchar_t act[16]{}; GetEnvironmentVariableW(L"WUWA_RECORDER_TRIAL",act,16); const bool on_card=!memory_asked(); ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context; StereoResize resize;
            check(CardPicture::make_device(nullptr,&test_device,&test_context)); resize.open(test_device.Get(),320,480);
            encoder.open(video,640,480,fps,4000000,true,rate,on_card?test_device.Get():nullptr);
            Watchdog watchdog; watchdog.stall_ms=3000;
            if (stall) watchdog.start([&] { end_stalled(out,Json{{"frames",watchdog.frames.load()},{"width",640},{"height",480}},encoder); });
            std::vector<BYTE> pixels(640*480*4); std::vector<int16_t> tone(rate/100*2); uint64_t tone_frames=0;
            const auto start=std::chrono::steady_clock::now();
            for (UINT frame=0;;++frame) {
                if (stall && frame==fps*3/2) { encoder.fill(encoder.time_of(frame)); if (std::wstring_view(act)==L"locked") { const Alone alone(test_context.Get()); Sleep(INFINITE); } Sleep(INFINITE); }
                if (on_card) {
                    const auto view=numbered_eye(test_device.Get(),int(frame%256)); resize.draw(test_context.Get(),view.Get(),view.Get(),false,false); Picture picture;
                    if (resize.take(test_context.Get(),encoder,picture)) encoder.add(picture,encoder.time_of(frame),0);
                } else {
                for (size_t i=0;i<pixels.size();i+=4) { pixels[i]=BYTE(frame*7); pixels[i+1]=BYTE(i/2560); pixels[i+2]=BYTE(i%2560/10); pixels[i+3]=255; }
                encoder.add(pixels,LONGLONG(frame)*10000000/fps,10000000/fps); }
                while (tone_frames*fps<uint64_t(frame+1)*rate) {
                    for (size_t i=0;i<tone.size()/2;++i) tone[i*2]=tone[i*2+1]=int16_t(8000*std::sin(2*std::acos(-1.0)*440*double(tone_frames+i)/rate));
                    encoder.add_sound(tone.data(),tone.size()/2,LONGLONG(tone_frames*10000000/rate),LONGLONG(tone.size()/2*10000000/rate));
                    tone_frames+=tone.size()/2;
                }
                watchdog.pulse(); watchdog.frames=frame+1;
                std::this_thread::sleep_until(start+std::chrono::milliseconds((frame+1)*1000/fps));
            }
        }
        if (argc==3 && (std::wstring_view(argv[1])==L"--self-test-kill" || std::wstring_view(argv[1])==L"--self-test-stall")) {
            // Kill: a writer killed after 3.5 s must leave a file that plays its first seconds, picture and sound.
            // Stall: a capture loop that blocks must be ended by the watchdog, with a report and a playable file.
            const bool stall=std::wstring_view(argv[1])==L"--self-test-stall";
            const std::filesystem::path target=argv[2];
            if (std::filesystem::exists(target)) throw std::runtime_error("Self-test output exists");
            wchar_t self[MAX_PATH]{}; GetModuleFileNameW(nullptr,self,MAX_PATH);
            std::wstring line=L"\""+std::wstring(self)+L"\" "+(stall?L"--self-test-stall-child":L"--self-test-writer")+L" \""+target.wstring()+L"\"";
            STARTUPINFOW startup{sizeof(startup)}; PROCESS_INFORMATION child{};
            if (!CreateProcessW(nullptr,line.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child))
                throw std::runtime_error("Cannot start the self-test child");
            DWORD code=STILL_ACTIVE;
            if (stall) {
                if (WaitForSingleObject(child.hProcess,20000)!=WAIT_OBJECT_0) { TerminateProcess(child.hProcess,1); throw std::runtime_error("Watchdog did not end a blocked recorder within 20 s"); }
                GetExitCodeProcess(child.hProcess,&code);
            } else {
                Sleep(3500); TerminateProcess(child.hProcess,1); WaitForSingleObject(child.hProcess,5000);
            }
            CloseHandle(child.hThread); CloseHandle(child.hProcess);
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            const auto video=stall?target/L"clean-sbs.mp4":target;
            const auto [frames,sound_samples]=readable_samples(video);
            MFShutdown(); media=false; CoUninitialize(); com=false;
            if (stall) {
                if (code!=0) throw std::runtime_error("Stalled recorder exited with code "+std::to_string(code));
                std::ifstream report_file(target/L"recording.json"); Json report=Json::parse(report_file);
                if (report.value("end_reason","")!="recorder_stalled") throw std::runtime_error("Stall report missing");
                if (frames<40) throw std::runtime_error("Stalled recording kept "+std::to_string(frames)+" frames; expected about 45");
                std::cout<<"Stalled loop: the watchdog wrote the report, closed the file and exited; "<<frames<<" frames, "<<sound_samples<<" sound samples readable.\n";
            } else {
                if (frames<60 || sound_samples==0) throw std::runtime_error("Killed recording kept "+std::to_string(frames)+" frames and "+std::to_string(sound_samples)+" sound samples");
                std::cout<<"Killed writer: "<<frames<<" frames and "<<sound_samples<<" sound samples still readable after 3.5 s (fragmented MP4).\n";
            }
            return 0;
        }
        if ((argc==3 || argc==4) && std::wstring_view(argv[1])==L"--self-test") {
            const UINT test_fps=argc==4 ? std::stoul(argv[3]) : 30;
            if (test_fps!=30 && test_fps!=45 && test_fps!=60) throw std::runtime_error("Self-test FPS must be 30, 45 or 60");
            const std::filesystem::path video=argv[2];
            if (std::filesystem::exists(video)) throw std::runtime_error("Self-test output exists");
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
            encoder.open(video,640,480,test_fps);
            std::vector<BYTE> pixels(640*480*4);
            for (int y=0;y<480;++y) for (int x=0;x<640;++x) {
                const auto i=(y*640+x)*4;
                pixels[i]=x>=320?255:0; pixels[i+1]=y>=240?255:0; pixels[i+2]=(x<320&&y<240)|| (x>=320&&y>=240)?255:0; pixels[i+3]=255;
                if (x%320>100 && x%320<140 && y>80 && y<120) { pixels[i]=96; pixels[i+1]=128; pixels[i+2]=160; }
            }
            // Exercise the same two-eye GPU path, including UNORM/SRGB parity.
            ComPtr<ID3D11Device> test_device; ComPtr<ID3D11DeviceContext> test_context;
            check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&test_device,nullptr,&test_context));
            ComPtr<ID3D11Texture2D> tex[2]; ComPtr<ID3D11ShaderResourceView> views[2];
            std::vector<BYTE> eye_pixels(320*480*4);
            for (int eye=0;eye<2;++eye) {
                for(int y=0;y<480;++y) memcpy(eye_pixels.data()+y*320*4,pixels.data()+(y*640+eye*320)*4,320*4);
                D3D11_TEXTURE2D_DESC d{}; d.Width=320; d.Height=480; d.MipLevels=d.ArraySize=1;
                d.Format=eye ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
                d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA data{eye_pixels.data(),320*4,0};
                check(test_device->CreateTexture2D(&d,&data,&tex[eye])); check(test_device->CreateShaderResourceView(tex[eye].Get(),nullptr,&views[eye]));
            }
            StereoResize resize; resize.open(test_device.Get(),320,480);
            std::vector<BYTE> resized; resize.read(test_context.Get(),views[0].Get(),views[1].Get(),false,true,resized);
            for (int y : {30,450}) for (int x : {30,600}) for (int c=0;c<4;++c)
                if (std::abs(int(resized[(y*640+x)*4+c])-int(pixels[(y*640+x)*4+c]))>1)
                    throw std::runtime_error("GPU eye resize changed color, order or orientation");
            for (int x : {120,440}) for (int c=0;c<3;++c)
                if (std::abs(int(resized[(100*640+x)*4+c])-int(pixels[(100*640+x)*4+c]))>1)
                    throw std::runtime_error("GPU resize changed UNORM/SRGB midtones");
            StereoResize smaller; smaller.open(test_device.Get(),160,240);
            std::vector<BYTE> reduced_pixels; smaller.read(test_context.Get(),views[0].Get(),views[1].Get(),false,true,reduced_pixels);
            for (int y : {15,50,225}) for (int x : {15,60,220,300}) for (int c=0;c<4;++c)
                if (std::abs(int(reduced_pixels[(y*320+x)*4+c])-int(pixels[(y*2*640+x*2)*4+c]))>1)
                    throw std::runtime_error("GPU downsize changed eye color or orientation");
            pixels=std::move(resized);
            for(UINT frame=0;frame<test_fps*2;++frame) encoder.add(pixels,frame*10000000ll/test_fps,10000000/test_fps);
            encoder.finish_pictures(0); encoder.close(); encoder.release(); MFShutdown(); media=false; CoUninitialize(); com=false;
            std::cout<<"Synthetic GPU SBS resize + RGB/orientation encoder test: "<<test_fps*2<<" frames, 640x480, "<<test_fps<<"fps; no game/VR access.\n"; return 0;
        }
        // Options first: --showcase (the left eye as a steadied 16:9 camera, showcase.mp4, instead of both eyes
        // side by side), --pitch=<degrees> with it (where that view looks, below (negative) or above the head),
        // --eye=left|right (that eye's whole view, left-eye.mp4 / right-eye.mp4: the side-by-side field of view in
        // one picture, at the game's own frame rate, not steadied), --sound (what the PC plays, as an AAC track),
        // --microphone=default|<endpoint ID> (a microphone mixed into that track), --mic-volume=<0..300> (its level in
        // percent, 100 as it comes) and --sound-files (each source also alone beside the video, raw, at its timing:
        // game.wav for what the PC plays, microphone.wav for the microphone).
        // --min-game-fps=<1..60> with --slow-seconds=<5..300> (1.2.7): end the recording when the game's own frame rate,
        // averaged over that many seconds of the time it holds the scene, is under that (slow_game.hpp). Off when absent.
        bool showcase=false, with_sound=false, pitched=false, sound_files=false; double pitch=showcase_default_pitch; int one_eye=-1;
        std::wstring microphone; int mic_volume=100, min_game_fps=0, slow_seconds=20;
        while (argc>1 && std::wstring_view(argv[1]).starts_with(L"--")) {
            const std::wstring_view option=argv[1];
            if (option==L"--showcase") showcase=true;
            else if (option==L"--sound") with_sound=true;
            else if (option==L"--sound-files") sound_files=true;
            else if (option.starts_with(L"--microphone=")) {
                microphone=std::wstring(option.substr(13));
                if (microphone.empty() || microphone.size()>200) throw std::runtime_error("Choose a microphone");
            } else if (option.starts_with(L"--mic-volume=")) {
                mic_volume=std::stoi(std::wstring(option.substr(13)));
                if (mic_volume<0 || mic_volume>300) throw std::runtime_error("Microphone volume must be 0..300 percent");
            }
            else if (option.starts_with(L"--min-game-fps=")) {
                min_game_fps=std::stoi(std::wstring(option.substr(15)));
                if (min_game_fps<1 || min_game_fps>60) throw std::runtime_error("Slow-game frame rate must be 1..60");
            } else if (option.starts_with(L"--slow-seconds=")) {
                slow_seconds=std::stoi(std::wstring(option.substr(15)));
                if (slow_seconds<5 || slow_seconds>300) throw std::runtime_error("Slow-game seconds must be 5..300");
            }
            else if (option==L"--eye=left") one_eye=0;
            else if (option==L"--eye=right") one_eye=1;
            else if (option.starts_with(L"--pitch=")) {
                const double degrees=std::stod(std::wstring(option.substr(8)));
                if (!(degrees>=-40 && degrees<=20)) throw std::runtime_error("Showcase pitch must be -40..20 degrees");
                pitch=degrees*std::acos(-1.0)/180; pitched=true;
            } else throw std::runtime_error("Unknown option");
            ++argv; --argc;
        }
        if (pitched && !showcase) throw std::runtime_error("--pitch needs --showcase");
        if (showcase && one_eye>=0) throw std::runtime_error("Choose --showcase or --eye, not both");
        if (argc!=7 && argc!=8) throw std::runtime_error("Expected [--showcase [--pitch=DEGREES] | --eye=left|right] [--sound] [--microphone=default|ID [--mic-volume=PERCENT]] [--sound-files] [--min-game-fps=FPS [--slow-seconds=SECONDS]] openvr_api.dll, game PID, new output folder, seconds (1..3600), FPS (10..60), eye width (640..2048), optional stop file");
        const UINT pid=std::stoul(argv[2]), seconds=std::stoul(argv[4]), fps=std::stoul(argv[5]), ew=std::stoul(argv[6]); out=argv[3];
        if (!pid||seconds<1||seconds>3600||fps<10||fps>60||ew<640||ew>2048||ew%2) throw std::runtime_error("Invalid recording bounds");
        // Ends the recording cleanly when the game exits (a crash included) instead of waiting out the time.
        const HANDLE game=OpenProcess(SYNCHRONIZE,FALSE,pid);
        if (std::filesystem::exists(out)) throw std::runtime_error("Output exists; refusing to overwrite");
        library=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!library) throw std::runtime_error("Cannot load OpenVR library");
        // Asked before VR_Init, which could start it. The test's stand-in (fake-openvr.cpp) has nothing to start.
        if (!GetProcAddress(library,"WuWaFakeOpenVR") && !steamvr_running()) throw std::runtime_error("SteamVR is not running; recorder will not launch it");
        const auto init=reinterpret_cast<uint32_t(__cdecl*)(vr::EVRInitError*,vr::EVRApplicationType,const char*)>(GetProcAddress(library,"VR_InitInternal2"));
        const auto get=reinterpret_cast<void*(__cdecl*)(const char*,vr::EVRInitError*)>(GetProcAddress(library,"VR_GetGenericInterface"));
        shutdown=reinterpret_cast<void(__cdecl*)()>(GetProcAddress(library,"VR_ShutdownInternal"));
        if (!init||!get||!shutdown) throw std::runtime_error("OpenVR exports missing");
        vr::EVRInitError error{}; init(&error,vr::VRApplication_Background,nullptr);
        if (error) throw std::runtime_error("Background OpenVR init failed"); initialized=true;
        auto system=static_cast<vr::IVRSystem*>(get(vr::IVRSystem_Version,&error));
        if (error||!system) throw std::runtime_error("VR system unavailable");
        auto compositor=static_cast<vr::IVRCompositor*>(get(vr::IVRCompositor_Version,&error));
        if (error||!compositor||compositor->GetCurrentSceneFocusProcess()!=pid) throw std::runtime_error("Requested game is not the compositor scene");
        int adapter_index{}; system->GetDXGIOutputInfo(&adapter_index);
        ComPtr<IDXGIFactory> factory; ComPtr<IDXGIAdapter> adapter;
        check(CreateDXGIFactory(IID_PPV_ARGS(&factory))); check(factory->EnumAdapters(adapter_index,&adapter));
        DXGI_ADAPTER_DESC card{}; check(adapter->GetDesc(&card));
        const double card_mb=double(card.DedicatedVideoMemory)/1048576.0;
        // The slow-game stop and its report (both styles).
        const auto slow_report=[&](const SlowGame& slow,const std::string& end_reason,double t) {
            Json r=Json::object();
            if (!slow.enabled()) return r;
            r["slow_game_rule"]={{"min_fps",min_game_fps},{"seconds",slow_seconds}};
            if (end_reason=="slow_game") r["slow_game"]={{"fps",std::round(10*slow.fps())/10},{"at_s",t}};
            return r;
        };
        ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
        const bool video_device=SUCCEEDED(CardPicture::make_device(adapter.Get(),&device,&context));
        if (!video_device) check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
        check(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); com=true; check(MFStartup(MF_VERSION)); media=true;
        // No output device or microphone (or an odd one): the picture is recorded with what opened, alone if nothing
        // did, and the report says why.
        const bool sounding=(with_sound || !microphone.empty()) && sound.open(with_sound,microphone,mic_volume);
        const auto sound_report=[&] { return report_sound(with_sound,!microphone.empty(),sounding,sound); };
        const auto sound_file=[&](const wchar_t* name) { return sound_files ? out/name : std::filesystem::path{}; };
        // Pictures stay on the graphics card where the trial run says they can (4.0.1); otherwise they go through main memory.
        std::string memory_reason; uint64_t left_out=0;
        const auto open_video=[&](const std::filesystem::path& file,UINT w,UINT h,UINT bitrate) {
            if (!video_device) memory_reason="no video device"; else if (!earlier_part_knows(out,w,h,memory_reason)) memory_reason=card_trial(card.AdapterLuid,w,h,fps,bitrate);
            const UINT sound_rate=sounding?sound.mixer.rate:0;
            if (memory_reason.empty()) try { encoder.open(file,w,h,fps,bitrate,true,sound_rate,device.Get()); return; }
                catch (const std::exception& e) { memory_reason=e.what(); encoder.abandon(); }
            encoder.open(file,w,h,fps,bitrate,true,sound_rate);
        };
        const auto picture_report=[&] {
            Json r{{"path",encoder.card?"graphics card":"main memory"},{"left_out",left_out}};
            if (!memory_reason.empty()) r["reason"]=memory_reason;
            if (encoder.card) r.update({{"waited",encoder.card->waited},{"repeated",encoder.repeated},{"skipped",encoder.skipped}});
            return r;
        };
        if (showcase || one_eye>=0) {
            // Showcase: the left eye cropped to 16:9 and steadied. One eye: the chosen eye whole, as the headset
            // shows it (the side-by-side field of view), with the pose of each frame logged for steadying later.
            const bool whole=one_eye>=0; const int eye_index=whole?one_eye:0;
            const auto vr_eye=static_cast<vr::EVREye>(eye_index);
            const std::string style=whole?(eye_index?"right_eye":"left_eye"):"showcase";
            Eye eye; eye.open(compositor,device.Get(),eye_index);
            float tan_l{},tan_r{},tan_t{},tan_b{}; system->GetProjectionRaw(vr_eye,&tan_l,&tan_r,&tan_t,&tan_b);
            const Quat eye_to_head=quat_from(system->GetEyeToHeadTransform(vr_eye));
            constexpr double max_angle=0.10, tau=0.35;
            const auto frame=whole?ShowcaseFrame{}:showcase_frame(tan_l,tan_r,tan_t,tan_b,max_angle+0.02,pitch);
            // Showcase: picture size 720 / 1024 / 1280 (or 1536) / 2048 px per eye maps to 720p / 1080p / 1440p / 2160p.
            // One eye: that width at the eye's own shape (square on most headsets), at the side-by-side bit density.
            const UINT ow=whole?ew:ew<=720?1280u:ew<=1024?1920u:ew<=1536?2560u:3840u;
            const UINT oh=whole?std::max(2u,static_cast<UINT>(std::lround(double(ew)*eye.height/eye.width/2))*2):ow*9/16;
            const UINT bitrate=whole?sbs_bitrate(ow,oh,fps):oh>=2160?60000000u:oh>=1440?40000000u:oh>=1080?24000000u:12000000u;
            const std::wstring video_name=whole?(eye_index?L"right-eye.mp4":L"left-eye.mp4"):L"showcase.mp4";
            if (!std::filesystem::create_directories(out)) throw std::runtime_error("Output appeared during startup; refusing to overwrite");
            output_created=true;
            open_video(out/video_name,ow,oh,bitrate);
            std::ofstream frames(out/L"frames.jsonl",std::ios::binary);
            if (!frames) throw std::runtime_error("Cannot write frame sidecar");
            ShowcaseCrop crop; crop.open(device.Get(),ow,oh);
            timeBeginPeriod(1);  // 2 ms polls: a new game frame is noticed within a few ms of arriving
            Steady steady; Picture picture,pending; std::vector<BYTE> pixels,print,last_print;
            Sleep(250); const auto start=std::chrono::steady_clock::now();
            if (sounding) sound.begin(encoder,qpc_100ns(),sound_file(L"game.wav"),sound_file(L"microphone.wav"));
            GpuLog gpu; gpu.start(out/L"gpu.jsonl",card.AdapterLuid,pid,card_mb,start);
            SlowGame slow(min_game_fps,slow_seconds);
            uint64_t count=0,unsteadied=0,too_soon=0; uint32_t last_index=0; bool have_index=false; const auto start_ms=utc();
            save_report(out/L"recording.json",{{"status","recording"},{"style",style},{"pid",pid},{"started_unix_ms",start_ms},{"width",ow},{"height",oh},{"fps_target",fps}});
            DiskWatch disk; disk.start(out,out/video_name);
            double pending_t=-1, waiting_since=-1; int full_in_a_row=0;
            std::string end_reason="time_limit"; Json pauses=Json::array(); double paused_at=-1, t=0;
            Watchdog watchdog;
            const auto stalled=[&](const char* note=nullptr) { Json r{{"style",style},{"pid",pid},{"started_unix_ms",start_ms},{"picture",picture_report()},
                {"frames",watchdog.frames.load()},{"width",ow},{"height",oh},{"bitrate",bitrate},{"fps_target",fps}}; if (note) r["stall_note"]=note; end_stalled(out,r,encoder); };
            watchdog.start(stalled); encoder.alive=[&] { watchdog.pulse(); };
            while (true) {
                watchdog.pulse(); watchdog.frames=count;
                t=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
                if (t>=seconds) break;
                encoder.fill(static_cast<LONGLONG>(t*10000000));
                if (steamvr_quitting(system)) { end_reason="steamvr_quit"; break; }
                if (disk.low) { end_reason="disk_low"; break; }
                if (std::filesystem::exists(out/L"STOP") || (argc==8&&std::filesystem::exists(argv[7]))) { end_reason="stopped"; break; }
                if (game && WaitForSingleObject(game,0)==WAIT_OBJECT_0) { end_reason="game_exited"; break; }
                if (compositor->GetCurrentSceneFocusProcess()!=pid) { if (paused_at<0) paused_at=t; slow.pause(t); Sleep(100); continue; }
                // A new game frame shows as a new frame index; its timing carries the pose it was rendered with.
                vr::Compositor_FrameTiming timing{sizeof(timing)}; const bool timed=compositor->GetFrameTiming(&timing);
                if (timed) {
                    gpu.note(timing.m_nFrameIndex); slow.sample(t,timing.m_nFrameIndex);
                    if (slow.slow()) { end_reason="slow_game"; break; }
                }
                if (timed && have_index && timing.m_nFrameIndex==last_index) { Sleep(2); continue; }
                // The mirror can trail the timing by a moment: wait (briefly) for the picture itself to change.
                crop.fingerprint(context.Get(),eye.view,eye.srgb,print);
                if (same_print(print,last_print)) {
                    if (waiting_since<0) waiting_since=t;
                    if (!timed || t-waiting_since<0.012) { Sleep(2); continue; }
                }
                waiting_since=-1; last_print=print;
                if (timed) { last_index=timing.m_nFrameIndex; have_index=true; }
                if (pending_t>=0 && t-pending_t<0.5/fps) { ++too_soon; continue; }  // the game runs faster than the video
                Quat view{},eye_pose{}; const bool posed=timed && timing.m_HmdPose.bPoseIsValid;
                if (posed) {
                    eye_pose=qmul(quat_from(timing.m_HmdPose.mDeviceToAbsoluteTracking),eye_to_head);
                    if (!whole) view=steady.update(eye_pose,t,tau,max_angle);
                } else ++unsteadied;
                const auto capture_begin=utc();
                if (whole) crop.draw_whole(context.Get(),eye.view,eye.srgb);
                else {
                    ShowcaseCrop::Constants c{{tan_l,tan_r,tan_t,tan_b},{float(frame.half_width),float(frame.half_height),float(frame.centre_x),float(frame.centre_y)}};
                    qrows(view,c.rows);
                    crop.draw_crop(context.Get(),eye.view,eye.srgb,c);
                }
                if (!count) crop.bytes(context.Get(),pixels);  // the first picture is looked at
                if (!crop.take(context.Get(),encoder,picture)) { ++left_out; if (++full_in_a_row>=50) { end_reason="recorder_stalled"; break; } continue; }  // 50 waits of 0.1 s
                full_in_a_row=0;
                if (compositor->GetCurrentSceneFocusProcess()!=pid) { if (paused_at<0) paused_at=t; slow.pause(t); continue; }  // frame discarded
                if (paused_at>=0) { pauses.push_back({{"from_s",paused_at},{"to_s",t}}); paused_at=-1; }
                if (!count&&!nonblack(pixels)) throw std::runtime_error("Blank initial mirror; no useful video");
                // Each frame lasts until the next one arrives, so the video keeps the game's real timing.
                if (encoder.card) encoder.add(picture,static_cast<LONGLONG>(t*10000000),0);
                else {
                    if (pending_t>=0) encoder.add(pending,static_cast<LONGLONG>(pending_t*10000000),static_cast<LONGLONG>((t-pending_t)*10000000));
                    std::swap(pending,picture);
                }
                pending_t=t;
                Json row{{"frame",count},{"video_seconds",t},{"capture_begin_ms",capture_begin},{"capture_end_ms",utc()},
                    {"clock_ms",GetTickCount64()},{"scene_frame",timed?Json(timing.m_nFrameIndex):Json(nullptr)}};
                if (!whole) row["steady"]={view.w,view.x,view.y,view.z};
                else if (posed) {
                    // The pose this frame was rendered with (eye orientation, head position in metres).
                    const auto& m=timing.m_HmdPose.mDeviceToAbsoluteTracking.m;
                    row["eye_pose"]={eye_pose.w,eye_pose.x,eye_pose.y,eye_pose.z}; row["head_position"]={m[0][3],m[1][3],m[2][3]};
                }
                frames<<row.dump()<<'\n';
                ++count; if (count%fps==0) frames.flush();
            }
            watchdog.finish(); if (end_reason=="recorder_stalled") stalled("The video encoder stopped taking pictures; the video ends at the last saved fragment.");  // it could hold up the end too
            gpu.finish(); disk.finish();
            if (encoder.card) encoder.finish_pictures(static_cast<LONGLONG>(std::min(t,double(seconds))*10000000));
            else if (pending_t>=0) encoder.add(pending,static_cast<LONGLONG>(pending_t*10000000),10000000/fps);
            sound.finish(); encoder.close(); timeEndPeriod(1);
            if (paused_at>=0) pauses.push_back({{"from_s",paused_at},{"to_s",t}});
            const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
            result={{"status","recorded"},{"style",style},{"end_reason",end_reason},{"scene_pauses",pauses},
                {"pid",pid},{"started_unix_ms",start_ms},{"frames",count},
                {"frames_faster_than_video",too_soon},{"width",ow},{"height",oh},{"bitrate",bitrate},
                {"fps_target",fps},{"captured_fps",count/elapsed},{"wall_seconds",elapsed},
                {"timing","each new game frame at its arrival time, in a video with an even frame rate (frames repeat where the game is slower)"},
                {"source_eye_size",{eye.width,eye.height}},{"eye_tangents",{tan_l,tan_r,tan_t,tan_b}},
                {"desktop_captured",false},{"input_sent",false}};
            if (whole) result.update({{"eye",eye_index?"right":"left"},{"video",std::filesystem::path(video_name).string()},
                {"frames_without_pose",unsteadied},
                {"method",std::string("OpenVR ")+(eye_index?"right":"left")+"-eye mirror, whole, resized; eye pose per frame in frames.jsonl"}});
            else result.update({{"frames_unsteadied",unsteadied},
                {"crop_half_tangents",{frame.half_width,frame.half_height}},{"crop_centre_tangents",{frame.centre_x,frame.centre_y}},{"pitch_degrees",pitch*180/std::acos(-1.0)},{"steady",{{"seconds",tau},{"margin_rad",max_angle}}},
                {"method","OpenVR left-eye mirror; 16:9 view across the eye's width, lens shifted to the pitch, steadied with the pose each frame was rendered with"}});
            result.update(sound_report()); result["gpu_memory"]=gpu.report(); result["picture"]=picture_report(); result.update(slow_report(slow,end_reason,t));
            save_report(out/L"recording.json",result);
        } else {
            Eye eyes[2]; for (int i=0;i<2;++i) eyes[i].open(compositor,device.Get(),i);
            if (eyes[0].width!=eyes[1].width || eyes[0].height!=eyes[1].height) throw std::runtime_error("Eye sizes differ");
            const UINT eh=std::max(2u,static_cast<UINT>(std::lround(double(ew)*eyes[0].height/eyes[0].width/2))*2);
            if (!std::filesystem::create_directories(out)) throw std::runtime_error("Output appeared during startup; refusing to overwrite");
            output_created=true;
            const UINT bitrate=sbs_bitrate(ew*2,eh,fps);
            open_video(out/L"clean-sbs.mp4",ew*2,eh,bitrate);
            std::ofstream frames(out/L"frames.jsonl",std::ios::binary);
            if (!frames) throw std::runtime_error("Cannot write frame sidecar");
            std::vector<BYTE> pixels; Picture picture; int full_in_a_row=0;
            StereoResize resize; resize.open(device.Get(),ew,eh);
            Sleep(250); const auto start=std::chrono::steady_clock::now();
            if (sounding) sound.begin(encoder,qpc_100ns(),sound_file(L"game.wav"),sound_file(L"microphone.wav"));
            GpuLog gpu; gpu.start(out/L"gpu.jsonl",card.AdapterLuid,pid,card_mb,start);
            SlowGame slow(min_game_fps,slow_seconds);
            uint64_t count=0; const auto start_ms=utc();
            save_report(out/L"recording.json",{{"status","recording"},{"pid",pid},{"started_unix_ms",start_ms},{"width",ew*2},{"height",eh},{"fps_target",fps}});
            DiskWatch disk; disk.start(out,out/L"clean-sbs.mp4");
            // A hitch, loading stall or hang can hand SteamVR's scene to another process. Nothing is read
            // then (another application is never captured); the video holds its last frame and resumes
            // when WuWa has the scene again, so one recording spans scene changes.
            std::string end_reason="time_limit"; Json pauses=Json::array(); double paused_at=-1, t=0;
            Watchdog watchdog;
            const auto stalled=[&](const char* note=nullptr) { Json r{{"pid",pid},{"started_unix_ms",start_ms},{"frames",watchdog.frames.load()},
                {"width",ew*2},{"height",eh},{"bitrate",bitrate},{"fps_target",fps},{"picture",picture_report()},
                {"source_eye_size",{eyes[0].width,eyes[0].height}},{"method","OpenVR per-eye mirror; GPU SBS resize"}}; if (note) r["stall_note"]=note; end_stalled(out,r,encoder); };
            watchdog.start(stalled); encoder.alive=[&] { watchdog.pulse(); };
            while (true) {
                watchdog.pulse(); watchdog.frames=count;
                const auto current=std::chrono::steady_clock::now();
                t=std::chrono::duration<double>(current-start).count();
                if (t>=seconds) break;
                encoder.fill(static_cast<LONGLONG>(t*10000000));
                if (steamvr_quitting(system)) { end_reason="steamvr_quit"; break; }
                if (disk.low) { end_reason="disk_low"; break; }
                if (std::filesystem::exists(out/L"STOP") || (argc==8&&std::filesystem::exists(argv[7]))) { end_reason="stopped"; break; }
                if (game && WaitForSingleObject(game,0)==WAIT_OBJECT_0) { end_reason="game_exited"; break; }
                if (compositor->GetCurrentSceneFocusProcess()!=pid) {
                    if (paused_at<0) paused_at=t;
                    slow.pause(t); Sleep(100); continue;
                }
                const auto capture_begin=utc();
                vr::Compositor_FrameTiming timing{sizeof(timing)}; const bool timed=compositor->GetFrameTiming(&timing);
                if (timed) {
                    gpu.note(timing.m_nFrameIndex); slow.sample(t,timing.m_nFrameIndex);
                    if (slow.slow()) { end_reason="slow_game"; break; }
                }
                resize.draw(context.Get(),eyes[0].view,eyes[1].view,eyes[0].srgb,eyes[1].srgb);
                if (!count) resize.bytes(context.Get(),pixels);  // the first picture is looked at
                if (!resize.take(context.Get(),encoder,picture)) { ++left_out; if (++full_in_a_row>=50) { end_reason="recorder_stalled"; break; } continue; }  // 50 waits of 0.1 s
                full_in_a_row=0;
                if (compositor->GetCurrentSceneFocusProcess()!=pid) { if (paused_at<0) paused_at=t; slow.pause(t); continue; }  // frame discarded
                if (paused_at>=0) { pauses.push_back({{"from_s",paused_at},{"to_s",t}}); paused_at=-1; }
                if (!count&&!nonblack(pixels)) throw std::runtime_error("Blank initial mirror; no useful video");
                const auto capture_end=utc();
                encoder.add(picture,static_cast<LONGLONG>(t*10000000),10000000/fps);
                frames<<Json{{"frame",count},{"video_seconds",t},{"capture_begin_ms",capture_begin},{"capture_end_ms",capture_end},
                    {"clock_ms",GetTickCount64()},{"scene_frame",timed?Json(timing.m_nFrameIndex):Json(nullptr)}}.dump()<<'\n';
                ++count; if (count%fps==0) frames.flush();
                const auto target=start+std::chrono::microseconds(static_cast<int64_t>((std::floor(t*fps)+1)*1000000/fps));
                const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(target-std::chrono::steady_clock::now()).count();
                if (remaining>0) Sleep(static_cast<DWORD>(remaining));
            }
            watchdog.finish(); if (end_reason=="recorder_stalled") stalled("The video encoder stopped taking pictures; the video ends at the last saved fragment.");  // it could hold up the end too
            gpu.finish(); disk.finish(); encoder.finish_pictures(static_cast<LONGLONG>(std::min(t,double(seconds))*10000000));
            sound.finish(); encoder.close();
            if (paused_at>=0) pauses.push_back({{"from_s",paused_at},{"to_s",t}});
            const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
            result={{"status","recorded"},{"end_reason",end_reason},{"scene_pauses",pauses},
                {"pid",pid},{"started_unix_ms",start_ms},{"frames",count},{"width",ew*2},{"height",eh},{"bitrate",bitrate},
                {"fps_target",fps},{"captured_fps",count/elapsed},{"wall_seconds",elapsed},
                {"timing","wall-clock presentation timestamps; encoder may repeat frames to meet target FPS"},
                {"source_eye_size",{eyes[0].width,eyes[0].height}},{"method","OpenVR per-eye mirror; GPU SBS resize"},
                {"stereo_gpu_synchronized",false},{"desktop_captured",false},{"input_sent",false}};
            result.update(sound_report()); result["gpu_memory"]=gpu.report(); result["picture"]=picture_report(); result.update(slow_report(slow,end_reason,t));
            save_report(out/L"recording.json",result);
        }
        shutdown(); initialized=false; FreeLibrary(library); library=nullptr; encoder.release(); MFShutdown(); media=false; CoUninitialize(); com=false;
        std::cout<<result.dump()<<'\n'; return 0;
    } catch (const std::exception& e) {
        // The reason first; then the file, which a broken graphics device can hold up: 5 s at most, as in end_stalled.
        if (output_created) std::ofstream(out/L"recording-error.txt")<<e.what()<<'\n';
        static std::atomic<bool> closed{false};
        std::thread([&] { try { sound.stop(); } catch (...) {} try { encoder.close(true); } catch (...) {} closed=true; }).detach();
        for (int i=0;i<500 && !closed;++i) Sleep(10);
        if (!closed) { std::cerr<<e.what()<<std::endl; ExitProcess(1); }
        encoder.release();
        if (initialized&&shutdown) shutdown(); if (library) FreeLibrary(library); if (media) MFShutdown(); if (com) CoUninitialize();
        std::cerr<<e.what()<<'\n'; return 1;
    }
}

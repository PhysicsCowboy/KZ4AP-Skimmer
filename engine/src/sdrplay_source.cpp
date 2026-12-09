#include "kz4ap/sdrplay_source.hpp"
#include "kz4ap/utc_time.hpp"

#if defined(KZ4AP_HAVE_SDRPLAY_HEADERS)
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <sdrplay_api.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <thread>

namespace kz4ap {

std::vector<int> sdrplay_sample_rates() { return {96000, 192000, 384000, 768000}; }

std::optional<SdrplayRatePlan> sdrplay_rate_plan(int sample_rate) {
    // The ADC at 3.072 MHz (14 bits below 6.048 MHz, by the API's specification) divided by the API's largest decimations: the
    // API takes an ADC rate of 2 MHz or more, so 62.5 kHz is the least it can give, and 48 kHz is not a rate of the radio's.
    switch (sample_rate) {
        case 96000: return SdrplayRatePlan{3072000.0, 32, 200};
        case 192000: return SdrplayRatePlan{3072000.0, 16, 200};
        case 384000: return SdrplayRatePlan{3072000.0, 8, 600};
        case 768000: return SdrplayRatePlan{3072000.0, 4, 1536};
        default: return std::nullopt;
    }
}

void check_sdrplay_settings(const SdrplaySettings& s) {
    if (!(s.center_hz >= 1000.0 && s.center_hz <= 2.0e9))
        throw std::invalid_argument("the center frequency must lie from 1 kHz to 2 GHz");
    if (!sdrplay_rate_plan(s.sample_rate)) throw std::invalid_argument("the sample rate must be 96, 192, 384 or 768 kHz");
    if (s.if_gain_reduction_db < 20 || s.if_gain_reduction_db > 59)
        throw std::invalid_argument("the IF gain reduction must lie from 20 to 59 dB");
    if (s.lna_state < 0 || s.lna_state > 9) throw std::invalid_argument("the LNA state must lie from 0 to 9");
}

std::vector<std::filesystem::path> sdrplay_library_candidates() {
    std::vector<std::filesystem::path> paths;
#if defined(_WIN32)
    wchar_t* from_environment = nullptr;
    std::size_t size = 0;
    if (_wdupenv_s(&from_environment, &size, L"KZ4AP_SDRPLAY_DLL") == 0 && from_environment != nullptr) {
        paths.emplace_back(from_environment);
        std::free(from_environment);
        return paths;
    }
    paths.emplace_back(L"sdrplay_api.dll");
    paths.emplace_back(L"C:\\Program Files\\SDRplay\\API\\x64\\sdrplay_api.dll");
#else
    if (const char* from_environment = std::getenv("KZ4AP_SDRPLAY_DLL"); from_environment != nullptr) {
        paths.emplace_back(from_environment);
        return paths;
    }
    paths.emplace_back("libsdrplay_api.so.3");
    paths.emplace_back("/usr/local/lib/libsdrplay_api.so");
#endif
    return paths;
}

#if !defined(KZ4AP_HAVE_SDRPLAY_HEADERS)

namespace {
const char* const kNoHeaders =
    "This program was built without the SDRplay API's headers, so it cannot drive a radio: install the SDRplay API and "
    "build it again.";
}  // namespace

struct SdrplaySource::Api {};

std::vector<SdrplayDevice> list_sdrplay_devices(const std::filesystem::path&) { throw std::runtime_error(kNoHeaders); }

SdrplaySource::SdrplaySource(const SdrplaySettings& settings, const std::filesystem::path&)
    : settings_(settings), sample_rate_(settings.sample_rate), center_hz_(settings.center_hz), ring_(2), recorder_(settings.sample_rate > 0 ? settings.sample_rate : 1),
      numbering_(settings.sample_rate > 0 ? settings.sample_rate : 1),
      clock_(settings.sample_rate > 0 ? settings.sample_rate : 1),
      fill_gaps_(settings.fill_gaps),
      clock_s_(settings.clock_s) {
    check_sdrplay_settings(settings);
    throw std::runtime_error(kNoHeaders);
}

SdrplaySource::~SdrplaySource() = default;
void SdrplaySource::stop_stream() {}
void SdrplaySource::on_samples(const short*, const short*, unsigned int, std::optional<std::uint32_t>, bool) {}
void SdrplaySource::fill(std::uint64_t) {}
void SdrplaySource::on_clock_loss(const ClockLoss&) {}
void SdrplaySource::on_overload(bool) {}
void SdrplaySource::on_gain(double) {}
void SdrplaySource::on_lost(const std::string&) {}
void SdrplaySource::set_gain(int, int) {}

#else

namespace {

#if defined(_WIN32)
using LibraryHandle = HMODULE;
LibraryHandle load_library(const std::filesystem::path& path) { return LoadLibraryW(path.c_str()); }
void* find_symbol(LibraryHandle library, const char* name) { return reinterpret_cast<void*>(GetProcAddress(library, name)); }
void free_library(LibraryHandle library) { FreeLibrary(library); }
#else
using LibraryHandle = void*;
LibraryHandle load_library(const std::filesystem::path& path) { return dlopen(path.c_str(), RTLD_NOW); }
void* find_symbol(LibraryHandle library, const char* name) { return dlsym(library, name); }
void free_library(LibraryHandle library) { dlclose(library); }
#endif

const char* model_name(unsigned char hardware) {
    switch (hardware) {
        case SDRPLAY_RSP1_ID: return "RSP1";
        case SDRPLAY_RSP1A_ID: return "RSP1A";
        case SDRPLAY_RSP1B_ID: return "RSP1B";
        case SDRPLAY_RSP2_ID: return "RSP2";
        case SDRPLAY_RSPduo_ID: return "RSPduo";
        case SDRPLAY_RSPdx_ID: return "RSPdx";
        case SDRPLAY_RSPdxR2_ID: return "RSPdx-R2";
        default: return "RSP";
    }
}

const char* const kNoService =
    "The SDRplay API service is not answering. Start it: Windows Services, \"SDRplay API Service\" (or RestartService.bat "
    "in the API's folder).";

// The API's entry points, found by name in the library loaded at run time, and the API opened: what listing the radios
// needs, and what taking one starts from.
struct ApiLibrary {
    LibraryHandle library = nullptr;
    sdrplay_api_Open_t open = nullptr;
    sdrplay_api_Close_t close = nullptr;
    sdrplay_api_ApiVersion_t version = nullptr;
    sdrplay_api_LockDeviceApi_t lock = nullptr;
    sdrplay_api_UnlockDeviceApi_t unlock = nullptr;
    sdrplay_api_GetDevices_t get_devices = nullptr;
    sdrplay_api_SelectDevice_t select = nullptr;
    sdrplay_api_ReleaseDevice_t release = nullptr;
    sdrplay_api_GetErrorString_t error_string = nullptr;
    sdrplay_api_GetDeviceParams_t get_params = nullptr;
    sdrplay_api_Init_t init = nullptr;
    sdrplay_api_Uninit_t uninit = nullptr;
    sdrplay_api_Update_t update = nullptr;
    bool opened = false;

    ApiLibrary() = default;
    ApiLibrary(const ApiLibrary&) = delete;
    ApiLibrary& operator=(const ApiLibrary&) = delete;

    template <class F>
    void bind(F& entry, const char* name) {
        entry = reinterpret_cast<F>(find_symbol(library, name));
        if (entry == nullptr)
            throw std::runtime_error(std::string("The SDRplay API library has no ") + name + ": is it version 3?");
    }

    std::string text(sdrplay_api_ErrT error) const {
        const char* s = error_string ? error_string(error) : nullptr;
        return s ? s : std::to_string(static_cast<int>(error));
    }

    // Loads the library (path, or else sdrplay_library_candidates()), finds its entry points, opens the API and checks its
    // version against the headers'. Touches no radio.
    void start(const std::filesystem::path& path) {
        std::vector<std::filesystem::path> candidates;
        if (path.empty()) candidates = sdrplay_library_candidates();
        else candidates.push_back(path);
        std::string tried;
        for (const std::filesystem::path& candidate : candidates) {
            library = load_library(candidate);
            if (library != nullptr) break;
            tried += (tried.empty() ? "" : ", ") + candidate.string();
        }
        if (library == nullptr)
            throw std::runtime_error("The SDRplay API is not installed: no library at " + tried +
                                     ". Install it from sdrplay.com, or set KZ4AP_SDRPLAY_DLL to its library.");

        bind(open, "sdrplay_api_Open");
        bind(close, "sdrplay_api_Close");
        bind(version, "sdrplay_api_ApiVersion");
        bind(lock, "sdrplay_api_LockDeviceApi");
        bind(unlock, "sdrplay_api_UnlockDeviceApi");
        bind(get_devices, "sdrplay_api_GetDevices");
        bind(select, "sdrplay_api_SelectDevice");
        bind(release, "sdrplay_api_ReleaseDevice");
        bind(error_string, "sdrplay_api_GetErrorString");
        bind(get_params, "sdrplay_api_GetDeviceParams");
        bind(init, "sdrplay_api_Init");
        bind(uninit, "sdrplay_api_Uninit");
        bind(update, "sdrplay_api_Update");

        sdrplay_api_ErrT error = open();
        if (error != sdrplay_api_Success)
            throw std::runtime_error(error == sdrplay_api_ServiceNotResponding || error == sdrplay_api_Fail
                                         ? std::string(kNoService)
                                         : "The SDRplay API did not open: " + text(error));
        opened = true;

        float api_version = 0.0f;
        error = version(&api_version);
        if (error == sdrplay_api_ServiceNotResponding) throw std::runtime_error(kNoService);
        if (error != sdrplay_api_Success) throw std::runtime_error("The SDRplay API gave no version: " + text(error));
        if (std::fabs(api_version - SDRPLAY_API_VERSION) > 0.001f)
            throw std::runtime_error("The SDRplay API is version " + std::to_string(api_version) + " and this program was built for " +
                                     std::to_string(SDRPLAY_API_VERSION) +
                                     ": the device structures may differ, so install that version or build again.");
    }

    ~ApiLibrary() {
        if (opened) close();
        if (library != nullptr) free_library(library);
    }
};

// The API's device lock (specification: LockDeviceApi), from listing the devices to taking one, let go on every way out.
class ApiLock {
public:
    explicit ApiLock(ApiLibrary& api) : api_(api) {
        const sdrplay_api_ErrT error = api_.lock();
        if (error != sdrplay_api_Success)
            throw std::runtime_error(error == sdrplay_api_ServiceNotResponding ? std::string(kNoService)
                                                                               : "The SDRplay API could not be locked: " + api_.text(error));
        held_ = true;
    }
    ApiLock(const ApiLock&) = delete;
    ApiLock& operator=(const ApiLock&) = delete;
    ~ApiLock() { unlock(); }
    void unlock() {
        if (!held_) return;
        held_ = false;
        api_.unlock();
    }

private:
    ApiLibrary& api_;
    bool held_ = false;
};

// The devices the API lists; the caller holds the lock.
std::vector<sdrplay_api_DeviceT> listed_devices(ApiLibrary& api) {
    sdrplay_api_DeviceT devices[SDRPLAY_MAX_DEVICES];
    unsigned int count = 0;
    const sdrplay_api_ErrT error = api.get_devices(devices, &count, SDRPLAY_MAX_DEVICES);
    if (error != sdrplay_api_Success)
        throw std::runtime_error(error == sdrplay_api_ServiceNotResponding ? std::string(kNoService)
                                                                           : "The SDRplay API could not list its devices: " + api.text(error));
    count = std::min(count, static_cast<unsigned int>(SDRPLAY_MAX_DEVICES));
    return {devices, devices + count};
}

std::string serial_of(const sdrplay_api_DeviceT& device) {
    std::size_t length = 0;
    while (length < sizeof device.SerNo && device.SerNo[length] != '\0') ++length;
    return std::string(device.SerNo, length);
}

// "1234567890 (RSP1A), 2345678901 (RSPdx)", for the messages.
std::string found_text(const std::vector<sdrplay_api_DeviceT>& devices) {
    std::string text;
    for (const sdrplay_api_DeviceT& device : devices)
        text += (text.empty() ? "" : ", ") + serial_of(device) + " (" + model_name(device.hwVer) + ")";
    return text;
}

const char* const kHowToChoose =
    "Name the one to open by its serial number: in kz4ap-skimmer, the Radio serial box or --sdrplay-serial SERIAL "
    "(--list-sdrplay lists them).";

}  // namespace

std::vector<SdrplayDevice> list_sdrplay_devices(const std::filesystem::path& library) {
    ApiLibrary api;
    api.start(library);
    std::vector<sdrplay_api_DeviceT> devices;
    {
        ApiLock lock(api);
        devices = listed_devices(api);
    }
    std::vector<SdrplayDevice> listed;
    for (const sdrplay_api_DeviceT& device : devices) listed.push_back({serial_of(device), model_name(device.hwVer)});
    return listed;
}

// The API, and the one device taken and started; let go of in that order's reverse (the base class's destructor last).
struct SdrplaySource::Api : ApiLibrary {
    bool selected = false;
    bool streaming = false;
    sdrplay_api_DeviceT device{};
    sdrplay_api_RxChannelParamsT* channel = nullptr;
    sdrplay_api_DeviceParamsT* params = nullptr;

    ~Api() {
        if (streaming) uninit(device.dev);
        if (selected) release(&device);
    }
};

// The API calls these on its own threads, with the source as the context.
struct SdrplayCallbacks {
    static void stream(short* xi, short* xq, sdrplay_api_StreamCbParamsT* params, unsigned int count, unsigned int reset, void* context) {
        auto* source = static_cast<SdrplaySource*>(context);
        if (source->trace_) {
            if (params != nullptr)
                source->trace_->block(true, params->firstSampleNum, count, params->numSamples, reset != 0, params->grChanged, params->rfChanged,
                                      params->fsChanged);
            else
                source->trace_->block(false, 0, count, 0, reset != 0, 0, 0, 0);
        }
        const std::optional<std::uint32_t> first =
            params != nullptr ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(params->firstSampleNum)) : std::nullopt;
        source->on_samples(xi, xq, count, first, reset != 0);
    }
    static void stream_b(short*, short*, sdrplay_api_StreamCbParamsT*, unsigned int, unsigned int, void*) {}
    static void trace_event(RadioTrace& trace, sdrplay_api_EventT id, sdrplay_api_TunerSelectT tuner, const sdrplay_api_EventParamsT* params) {
        const int t = static_cast<int>(tuner);
        switch (id) {
            case sdrplay_api_GainChange:
                if (params != nullptr)
                    trace.event("gain_change", t, params->gainParams.gRdB, params->gainParams.lnaGRdB, params->gainParams.currGain);
                else
                    trace.event("gain_change", t);
                break;
            case sdrplay_api_PowerOverloadChange:
                trace.event("power_overload_change", t, std::nullopt, std::nullopt, std::nullopt,
                            params == nullptr ? nullptr
                            : params->powerOverloadParams.powerOverloadChangeType == sdrplay_api_Overload_Detected ? "detected"
                                                                                                                 : "corrected");
                break;
            case sdrplay_api_DeviceRemoved: trace.event("device_removed", t); break;
            case sdrplay_api_RspDuoModeChange: trace.event("rspduo_mode_change", t); break;
            case sdrplay_api_DeviceFailure: trace.event("device_failure", t); break;
            default: trace.event("event_other", t); break;
        }
    }
    static void event(sdrplay_api_EventT id, sdrplay_api_TunerSelectT tuner, sdrplay_api_EventParamsT* params, void* context) {
        auto* source = static_cast<SdrplaySource*>(context);
        if (source->trace_) trace_event(*source->trace_, id, tuner, params);
        switch (id) {
            case sdrplay_api_PowerOverloadChange: {
                const bool detected = params->powerOverloadParams.powerOverloadChangeType == sdrplay_api_Overload_Detected;
                source->on_overload(detected);
                // The API asks for an acknowledgment of each change (specification, section 3.17).
                if (source->trace_) source->trace_->update("overload_ack", static_cast<int>(tuner));
                source->api_->update(source->api_->device.dev, tuner, sdrplay_api_Update_Ctrl_OverloadMsgAck, sdrplay_api_Update_Ext1_None);
                break;
            }
            case sdrplay_api_GainChange: source->on_gain(params->gainParams.currGain); break;
            case sdrplay_api_DeviceRemoved: source->on_lost("The radio was unplugged."); break;
            case sdrplay_api_DeviceFailure: source->on_lost("The radio failed."); break;
            default: break;
        }
    }
};

SdrplaySource::SdrplaySource(const SdrplaySettings& settings, const std::filesystem::path& library)
    : settings_(settings),
      sample_rate_(settings.sample_rate),
      center_hz_(settings.center_hz),
      ring_(static_cast<std::size_t>(kRingS * (settings.sample_rate > 0 ? settings.sample_rate : 1))),
      recorder_(settings.sample_rate > 0 ? settings.sample_rate : 1),
      numbering_(settings.sample_rate > 0 ? settings.sample_rate : 1),
      clock_(settings.sample_rate > 0 ? settings.sample_rate : 1),
      fill_gaps_(settings.fill_gaps),
      clock_s_(settings.clock_s),
      api_(std::make_unique<Api>()) {
    check_sdrplay_settings(settings);
    const SdrplayRatePlan plan = *sdrplay_rate_plan(settings.sample_rate);
    api_->start(library);

    // The device with exactly the serial asked for, and no other: with two radios on the machine, the first listed may be
    // the operator's other one. The lock is let go as the scope ends, by any way out.
    sdrplay_api_ErrT error = sdrplay_api_Success;
    {
        ApiLock lock(*api_);
        const std::vector<sdrplay_api_DeviceT> devices = listed_devices(*api_);
        if (devices.empty())
            throw std::runtime_error(
                "No SDRplay radio found. Is it plugged in? If another program is using it, close that program.");
        if (settings.serial.empty())
            throw std::runtime_error("No SDRplay radio was named, so none was opened. Found: " + found_text(devices) + ". " +
                                     kHowToChoose);
        const auto match = std::find_if(devices.begin(), devices.end(),
                                        [&](const sdrplay_api_DeviceT& device) { return serial_of(device) == settings.serial; });
        if (match == devices.end())
            throw std::runtime_error("No SDRplay radio has the serial number \"" + settings.serial +
                                     "\", so none was opened. Found: " + found_text(devices) + ". " + kHowToChoose);
        api_->device = *match;
        if (api_->device.hwVer == SDRPLAY_RSPduo_ID) {
            api_->device.tuner = sdrplay_api_Tuner_A;
            api_->device.rspDuoMode = sdrplay_api_RspDuoMode_Single_Tuner;
        }
        error = api_->select(&api_->device);
    }
    if (error != sdrplay_api_Success)
        throw std::runtime_error("The SDRplay radio " + settings.serial + " could not be taken: " + api_->text(error) +
                                 ". Is another program using it?");
    api_->selected = true;

    error = api_->get_params(api_->device.dev, &api_->params);
    if (error != sdrplay_api_Success || api_->params == nullptr || api_->params->devParams == nullptr)
        throw std::runtime_error("The SDRplay API gave no device parameters: " + api_->text(error));
    api_->channel = api_->device.tuner == sdrplay_api_Tuner_B ? api_->params->rxChannelB : api_->params->rxChannelA;
    if (api_->channel == nullptr) throw std::runtime_error("The SDRplay API gave no channel parameters.");

    api_->params->devParams->fsFreq.fsHz = plan.adc_hz;
    sdrplay_api_TunerParamsT& tuner = api_->channel->tunerParams;
    tuner.rfFreq.rfHz = settings.center_hz;
    tuner.bwType = static_cast<sdrplay_api_Bw_MHzT>(plan.bandwidth_khz);
    tuner.ifType = sdrplay_api_IF_Zero;
    tuner.gain.gRdB = settings.if_gain_reduction_db;
    tuner.gain.LNAstate = static_cast<unsigned char>(settings.lna_state);
    sdrplay_api_ControlParamsT& control = api_->channel->ctrlParams;
    control.agc.enable = sdrplay_api_AGC_DISABLE;
    control.decimation.enable = plan.decimation > 1 ? 1 : 0;
    control.decimation.decimationFactor = static_cast<unsigned char>(plan.decimation);
    control.decimation.wideBandSignal = 1;  // the half-band filters, flat over the span, not the cheap box

    convert_.resize(4096);
    if (!settings.trace_path.empty()) trace_ = std::make_unique<RadioTrace>(settings.trace_path);
    sdrplay_api_CallbackFnsT callbacks{};
    callbacks.StreamACbFn = SdrplayCallbacks::stream;
    callbacks.StreamBCbFn = SdrplayCallbacks::stream_b;
    callbacks.EventCbFn = SdrplayCallbacks::event;
    error = api_->init(api_->device.dev, &callbacks, this);
    if (error != sdrplay_api_Success) throw std::runtime_error("The SDRplay radio did not start: " + api_->text(error));
    api_->streaming = true;

    description_ = std::string("SDRplay ") + model_name(api_->device.hwVer) + " " + api_->device.SerNo;
}

void SdrplaySource::stop_stream() {
    std::call_once(stopped_, [this] {
        // The API's threads call back until Uninit returns; after it, the clock check is this thread's alone.
        if (api_->streaming) {
            api_->uninit(api_->device.dev);
            api_->streaming = false;
        }
        clock_.finish();
        for (const ClockLoss& loss : clock_.found()) on_clock_loss(loss);
        unjudged_at_end_ms_.store(clock_.unjudged_at_end_ms());
        unjudged_at_end_.store(clock_.unjudged_at_end());
    });
}

SdrplaySource::~SdrplaySource() {
    // First the stream: the API's threads call back until Uninit returns, and an event's handler reads api_. So api_ stays
    // whole until they have stopped; the recorder's producer is gone then too. The clock check's last losses go to the recording.
    stop_stream();
    recorder_.stop();
    api_.reset();
}

void SdrplaySource::on_samples(const short* xi, const short* xq, unsigned int count, std::optional<std::uint32_t> first_number,
                               bool reset) {
    // The API sets reset on its first block as well: only a later one is a restart of the stream.
    if (reset && received_.load(std::memory_order_relaxed) > 0) resets_.fetch_add(1, std::memory_order_relaxed);
    // The block's arrival by the performance counter, for the clock check (DeliveryClock).
    static const double kTicksPerS = performance_ticks_per_s();
    const double now_s = clock_s_ ? clock_s_() : static_cast<double>(performance_ticks()) / kTicksPerS;
    if (first_number) {
        // The stream's index of this block's first sample, the filler before it counted: its time is that over the rate.
        const std::uint64_t at = received_.load(std::memory_order_relaxed) + filled_.load(std::memory_order_relaxed);
        // The zeros the numbers call for, put in only if filling is on (SdrplaySettings::fill_gaps; off by default).
        std::uint64_t zeros = numbering_.on_block(*first_number, count, reset, at);
        if (!fill_gaps_) zeros = 0;
        numbers_trusted_.store(numbering_.trusted(), std::memory_order_relaxed);
        numbers_ever_trusted_.store(numbering_.ever_trusted(), std::memory_order_relaxed);
        numbered_steps_.store(numbering_.steps_checked(), std::memory_order_relaxed);
        unmatched_steps_.store(numbering_.steps_unmatched(), std::memory_order_relaxed);
        std::optional<StreamGap> event = numbering_.event();
        if (event && !fill_gaps_) event->filled = false;
        if (event) {
            // Where the decoder meets it: its stream time counts the samples it was given (StreamRunner), so the ones the ring
            // has dropped by now are not counted. Its UTC is the wall clock's: from every sample the radio made, filler included.
            const std::uint64_t dropped = dropped_.load(std::memory_order_relaxed);
            RadioGap gap{*event, 0.0, std::nullopt};
            gap.gap.at_sample = at > dropped ? at - dropped : 0;
            gap.stream_s = static_cast<double>(gap.gap.at_sample) / sample_rate_;
            // The samples the radio made before it: received, filled and found lost so far.
            const std::uint64_t made = at + lost_samples_.load(std::memory_order_relaxed);
            if (const std::optional<std::int64_t> start = start_.unix_ms())
                gap.utc_unix_ms = *start + static_cast<std::int64_t>(std::llround(static_cast<double>(made) * 1000.0 / sample_rate_));
            if (event->kind == StreamGap::Kind::Numbering) {
                skips_.fetch_add(1, std::memory_order_relaxed);
                skipped_.fetch_add(event->samples, std::memory_order_relaxed);
                clock_.on_numbering_skip(now_s, event->samples);
                if (trace_) trace_->numbering(*first_number, event->samples, false);
            } else if (event->kind == StreamGap::Kind::NumberingBack) {
                steps_back_.fetch_add(1, std::memory_order_relaxed);
                if (trace_) trace_->numbering(*first_number, event->samples, true);
            }
            {
                std::lock_guard lock(gaps_mutex_);
                if (gaps_.size() < kMaxRadioGapsKept) gaps_.push_back(gap);
            }
            recorder_.note_gap(*event, gap.utc_unix_ms);
        }
        if (zeros > 0) fill(zeros);
    }
    received_.fetch_add(count, std::memory_order_relaxed);
    // The clock check, after the numbers (so a skip at this block is known to it); a loss is reported about 60 s after it.
    clock_.on_block(now_s, count);
    clock_armed_.store(clock_.armed(), std::memory_order_relaxed);
    if (const std::optional<double> ppm = clock_.rate_offset_ppm()) {
        rate_offset_ppm_.store(*ppm, std::memory_order_relaxed);
        have_rate_offset_.store(true, std::memory_order_relaxed);
    }
    // The stream's start, once: the system clock at its first block with samples, less that block's length (LiveStart).
    start_.on_block(count, sample_rate_, system_unix_ms);
    recorder_.push(xi, xq, count);
    // After the recorder has this block, so that its count and received_ agree when a loss is placed back in the file.
    for (const ClockLoss& loss : clock_.found()) on_clock_loss(loss);
    if (convert_.size() < count) convert_.resize(count);  // once, at the first block larger than any before
    constexpr float kScale = 1.0f / 32768.0f;  // as WavIqReader, so a recording of this reads the same
    for (unsigned int i = 0; i < count; ++i) convert_[i] = Sample(xi[i] * kScale, xq[i] * kScale);
    const std::size_t taken = ring_.push(std::span<const Sample>(convert_.data(), count));
    if (taken < count) {
        dropped_.fetch_add(count - taken, std::memory_order_relaxed);
        overflowed_.store(true, std::memory_order_release);
    }
}

void SdrplaySource::on_clock_loss(const ClockLoss& loss) {
    losses_.fetch_add(1, std::memory_order_relaxed);
    if (loss.confirmed) losses_confirmed_.fetch_add(1, std::memory_order_relaxed);
    // Its place: the samples received before it (the clock check's count, which is received_'s) and the zeros filled by now (a
    // fill since then makes it late by that fill), less those the ring has dropped by now, as for the numbers' events.
    const std::uint64_t received = received_.load(std::memory_order_relaxed);
    const std::uint64_t filled = filled_.load(std::memory_order_relaxed);
    const std::uint64_t dropped = dropped_.load(std::memory_order_relaxed);
    const std::uint64_t at = loss.at_received + filled;
    RadioGap gap{StreamGap{StreamGap::Kind::Lost, at > dropped ? at - dropped : 0, loss.samples, false, loss.confirmed}, 0.0, std::nullopt};
    gap.stream_s = static_cast<double>(gap.gap.at_sample) / sample_rate_;
    // Its UTC: from every sample the radio made before it, the losses found before it counted.
    const std::uint64_t made = at + lost_samples_.fetch_add(loss.samples, std::memory_order_relaxed);
    if (const std::optional<std::int64_t> start = start_.unix_ms())
        gap.utc_unix_ms = *start + static_cast<std::int64_t>(std::llround(static_cast<double>(made) * 1000.0 / sample_rate_));
    {
        std::lock_guard lock(gaps_mutex_);
        if (gaps_.size() < kMaxRadioGapsKept) {
            // Found late: put in its place in stream order.
            const auto place = std::upper_bound(gaps_.begin(), gaps_.end(), gap.gap.at_sample,
                                                [](std::uint64_t a, const RadioGap& g) { return a < g.gap.at_sample; });
            gaps_.insert(place, gap);
        }
    }
    recorder_.note_gap_back(gap.gap, received - loss.at_received, gap.utc_unix_ms);
    if (trace_) trace_->loss(loss.samples, loss.confirmed);
}

void SdrplaySource::fill(std::uint64_t count) {
    // Exact zeros, 0 FS: a silence of the gap's length, so that stream time stays with wall time (docs/signal-processing.md, A.9b,
    // "Gaps in the radio's stream").
    filled_.fetch_add(count, std::memory_order_relaxed);
    recorder_.push_zeros(static_cast<std::size_t>(count));
    std::fill(convert_.begin(), convert_.end(), Sample{});
    for (std::uint64_t done = 0; done < count;) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(count - done, convert_.size()));
        const std::size_t taken = ring_.push(std::span<const Sample>(convert_.data(), n));
        if (taken < n) {
            dropped_.fetch_add(n - taken, std::memory_order_relaxed);
            overflowed_.store(true, std::memory_order_release);
        }
        done += n;
    }
}

void SdrplaySource::on_overload(bool detected) { overload_ = detected; }

void SdrplaySource::on_gain(double gain_db) {
    gain_db_ = gain_db;
    have_gain_ = true;
}

void SdrplaySource::on_lost(const std::string& message) {
    {
        std::lock_guard lock(mutex_);
        lost_message_ = message;
    }
    lost_ = true;
}

void SdrplaySource::set_gain(int if_gain_reduction_db, int lna_state) {
    SdrplaySettings next = settings_;
    next.if_gain_reduction_db = if_gain_reduction_db;
    next.lna_state = lna_state;
    check_sdrplay_settings(next);
    std::lock_guard lock(mutex_);
    api_->channel->tunerParams.gain.gRdB = if_gain_reduction_db;
    api_->channel->tunerParams.gain.LNAstate = static_cast<unsigned char>(lna_state);
    if (trace_) trace_->update("gain", static_cast<int>(api_->device.tuner));
    const sdrplay_api_ErrT error =
        api_->update(api_->device.dev, api_->device.tuner, sdrplay_api_Update_Tuner_Gr, sdrplay_api_Update_Ext1_None);
    if (error != sdrplay_api_Success) {
        api_->channel->tunerParams.gain.gRdB = settings_.if_gain_reduction_db;
        api_->channel->tunerParams.gain.LNAstate = static_cast<unsigned char>(settings_.lna_state);
        throw std::runtime_error("The radio refused that gain: " + api_->text(error) + " (a model has fewer LNA states in some bands).");
    }
    settings_ = next;
}

#endif  // KZ4AP_HAVE_SDRPLAY_HEADERS

RadioStatus SdrplaySource::radio_status() const {
    RadioStatus status;
    status.overload = overload_.load();
    if (have_gain_.load()) status.gain_db = gain_db_.load();
    status.resets = resets_.load();
    status.received = received_.load();
    status.losses = losses_.load();
    status.lost_samples = lost_samples_.load();
    status.losses_confirmed = losses_confirmed_.load();
    status.unjudged_at_end = unjudged_at_end_.load();
    status.unjudged_at_end_ms = unjudged_at_end_ms_.load();
    status.clock_armed = clock_armed_.load();
    if (have_rate_offset_.load()) status.rate_offset_ppm = rate_offset_ppm_.load();
    status.numbering_skips = skips_.load();
    status.numbering_skipped_samples = skipped_.load();
    status.filled_samples = filled_.load();
    status.numbering_steps_back = steps_back_.load();
    status.fills_gaps = fill_gaps_;
    status.numbers_trusted = numbers_trusted_.load();
    status.numbers_ever_trusted = numbers_ever_trusted_.load();
    status.numbered_steps = numbered_steps_.load();
    status.unmatched_steps = unmatched_steps_.load();
    std::lock_guard lock(mutex_);
    status.if_gain_reduction_db = settings_.if_gain_reduction_db;
    status.lna_state = settings_.lna_state;
    return status;
}

std::vector<RadioGap> SdrplaySource::radio_gaps() const {
    std::lock_guard lock(gaps_mutex_);
    return gaps_;
}

std::optional<RadioTraceStatus> SdrplaySource::radio_trace_status() const {
    if (!trace_) return std::nullopt;
    return RadioTraceStatus{trace_->path(), trace_->rows(), trace_->lost(), trace_->error()};
}

IqRead SdrplaySource::read(std::span<Sample> out, std::chrono::milliseconds timeout) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point deadline = Clock::now() + timeout;
    for (;;) {
        if (overflowed_.exchange(false, std::memory_order_acq_rel)) dropped_.fetch_add(ring_.clear(), std::memory_order_relaxed);
        const std::size_t got = ring_.pop(out);
        if (got > 0) return IqRead{got, false};
        if (lost_.load()) {
            std::lock_guard lock(mutex_);
            throw std::runtime_error(lost_message_);
        }
        if (interrupted_.load() || Clock::now() >= deadline) return {};
        // The ring has no way to wake a reader without the producer's touching a lock: a short sleep, against a hop of 21.33 ms.
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

}  // namespace kz4ap

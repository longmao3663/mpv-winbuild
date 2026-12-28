// SPDX-License-Identifier: GPL-2.0-or-later
// One manually selected Sony P7 FEL experiment. Native writes occur only in
// this executable's supervise mode, after an exact baseline and pinned child.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <bcrypt.h>
#include <nvapi.h>
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <cwchar>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <vector>
#include "tvled-hdmi-state.h"
#include "tvled-link-observer.inc"
#include "tvled-stop-contract.h"
#include "tvled-sdk-pin.inc"
#include "tvled-v8-native-contract.h"

int tvled_v8_mock_selftest();
namespace native_guard {
using namespace tvled_v8;
using namespace tvled_v8::native;

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(other.value) { other.value = INVALID_HANDLE_VALUE; }
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            reset();
            value = other.value;
            other.value = INVALID_HANDLE_VALUE;
        }
        return *this;
    }
    ~Handle() { reset(); }
    void reset() {
        if (value != INVALID_HANDLE_VALUE && value != nullptr) CloseHandle(value);
        value = INVALID_HANDLE_VALUE;
    }
    bool ok() const { return value != INVALID_HANDLE_VALUE && value != nullptr; }
    explicit operator bool() const { return ok(); }
};

struct Trace {
    Handle file;
    std::string basename;
    bool open(const std::wstring& root, const std::string& id) {
        basename = "tvled-v8-native-" + id + ".log";
        std::wstring path = root + L"\\" + std::wstring(basename.begin(), basename.end());
        file = Handle(CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                                  CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        return file.ok() && line("V8 Sony native experiment begin") && line("api_policy=public-only no-save no-delete no-mode4 no-unknown-rollback");
    }
    bool line(const char* format, ...) {
        if (!file.ok()) return false;
        char buffer[1200]{};
        const int prefix = std::snprintf(buffer, sizeof(buffer), "tick=%llu ",
                                         static_cast<unsigned long long>(GetTickCount64()));
        if (prefix <= 0 || prefix >= static_cast<int>(sizeof(buffer))) return false;
        va_list args;
        va_start(args, format);
        const int written = std::vsnprintf(buffer + prefix, sizeof(buffer) - static_cast<size_t>(prefix), format, args);
        va_end(args);
        if (written < 0 || static_cast<size_t>(prefix) + static_cast<size_t>(written) + 1 >= sizeof(buffer)) return false;
        const size_t length = static_cast<size_t>(prefix) + static_cast<size_t>(written);
        buffer[length] = '\n';
        DWORD done = 0;
        return WriteFile(file.value, buffer, static_cast<DWORD>(length + 1), &done, nullptr) &&
            done == length + 1;
    }
};

bool sha256_file(HANDLE file, const char* expected) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD object_size = 0, returned = 0;
    bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size),
                          sizeof(object_size), &returned, 0) >= 0 && object_size <= 65536;
    std::vector<unsigned char> object(object_size);
    unsigned char digest[32]{}, buffer[65536];
    if (ok) ok = BCryptCreateHash(algorithm, &hash, object.data(), object_size, nullptr, 0, 0) >= 0;
    while (ok) {
        DWORD count = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &count, nullptr)) {
            ok = false;
            break;
        }
        if (!count) break;
        ok = BCryptHashData(hash, buffer, count, 0) >= 0;
    }
    if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    char hex[65]{};
    for (unsigned i = 0; i < 32; ++i) std::snprintf(hex + 2 * i, 3, "%02X", digest[i]);
    return ok && _stricmp(hex, expected) == 0;
}

bool locked_artifact(const std::wstring& path, const char* digest) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    wchar_t resolved[32768]{};
    const std::wstring expected = L"\\\\?\\" + path;
    return file.ok() && GetFileInformationByHandle(file.value, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        info.nFileSizeHigh == 0 && info.nFileSizeLow != 0 &&
        GetFinalPathNameByHandleW(file.value, resolved, 32768, FILE_NAME_NORMALIZED) == expected.size() &&
        _wcsicmp(expected.c_str(), resolved) == 0 && sha256_file(file.value, digest);
}

#define TVLED_V8_STRING_IMPL(x) #x
#define TVLED_V8_STRING(x) TVLED_V8_STRING_IMPL(x)
#ifdef TVLED_V8_RENDERER_HASH_TOKEN
static constexpr char renderer_sha[] = TVLED_V8_STRING(TVLED_V8_RENDERER_HASH_TOKEN);
static_assert(sizeof(renderer_sha) == 65, "expected renderer SHA-256");
#else
static constexpr char renderer_sha[] = "unbound";
#endif
bool artifacts(const std::wstring& root) {
    if (!locked_artifact(root + L"\\windows-tvled-hdmi-v8-film-live.exe",
                         renderer_sha) ||
        !locked_artifact(root + L"\\tvled-hdmi-carrier.hlsl",
                         "565688460A9F882DFC9AC89382E927648966071513D4F62749407695186C7DC1") ||
        !locked_artifact(root + L"\\libplacebo-tvled-candidate.dll",
                         "DD7CD006306109D4DAFBA467A5722BE5AB86B436E5D0F1E30C502317CD3CBA81")) return false;
    const std::wstring bin = root + L"\\win-dv-sony-hdr-sdk\\bin\\";
    for (const auto& item : pinned_sdk_dlls)
        if (!locked_artifact(bin + item.name, item.hash)) return false;
    return true;
}

std::string random_id() {
    unsigned char bytes[16]{};
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return {};
    char text[33]{};
    for (unsigned i = 0; i < 16; ++i) std::snprintf(text + 2 * i, 3, "%02x", bytes[i]);
    return text;
}

std::wstring module_root() {
    wchar_t path[32768]{};
    const DWORD size = GetModuleFileNameW(nullptr, path, 32768);
    if (!size || size >= 32768) return {};
    std::wstring value(path, size);
    const auto slash = value.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash < 3) return {};
    value.resize(slash);
    for (auto& ch : value) ch = static_cast<wchar_t>(std::towlower(ch));
    return value;
}

std::string narrow_ascii(const wchar_t* text) {
    std::string out;
    if (!text) return out;
    for (; *text; ++text) {
        if (*text < 0x21 || *text > 0x7e) return {};
        out.push_back(static_cast<char>(*text));
    }
    return out;
}

std::wstring widen(const std::string& text) {
    return std::wstring(text.begin(), text.end());
}

std::wstring quote(const std::wstring& value) {
    return L"\"" + value + L"\"";
}

uint64_t process_birth(HANDLE process);
struct WindowVisibilityProbe { DWORD pid{}; bool safe{true}; };
BOOL CALLBACK check_requester_window(HWND hwnd, LPARAM data) {
    auto& probe=*reinterpret_cast<WindowVisibilityProbe*>(data);
    DWORD pid{};
    const DWORD thread=GetWindowThreadProcessId(hwnd,&pid);
    if (!thread || !pid) { probe.safe=false; return FALSE; }
    if (pid!=probe.pid) return TRUE;
    if (IsWindowVisible(hwnd)) { probe.safe=false; return FALSE; }
    DWORD confirmed{};
    if (!IsWindow(hwnd) || GetWindowThreadProcessId(hwnd,&confirmed)!=thread ||
        confirmed!=probe.pid) { probe.safe=false; return FALSE; }
    return TRUE;
}
// Read actual requester HWNDs. This does not attest physical carrier, scanout,
// or unrelated overlay absence.
bool requester_hidden(DWORD pid,uint64_t birth) {
    if (!pid || !birth) return false;
    Handle process(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    DWORD parent_session{},self_session{};
    if(!process.ok() || process_birth(process.value)!=birth ||
       WaitForSingleObject(process.value,0)!=WAIT_TIMEOUT ||
       !ProcessIdToSessionId(pid,&parent_session) ||
       !ProcessIdToSessionId(GetCurrentProcessId(),&self_session) ||
       parent_session!=self_session) return false;
    WindowVisibilityProbe probe{pid,true};
    return EnumWindows(check_requester_window,reinterpret_cast<LPARAM>(&probe)) &&
        probe.safe && WaitForSingleObject(process.value,0)==WAIT_TIMEOUT &&
        process_birth(process.value)==birth;
}
bool requester_ok(DWORD pid, const std::wstring& root, uint64_t& birth) {
    bool actual_parent = false;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot.ok()) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot.value, &entry); more; more = Process32NextW(snapshot.value, &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId()) {
            actual_parent = entry.th32ParentProcessID == pid;
            break;
        }
    }
    if (!actual_parent) return false;
    Handle process(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    wchar_t path[32768]{};
    DWORD size = 32768;
    if (!process.ok() || !QueryFullProcessImageNameW(process.value, 0, path, &size) || !size) return false;
    birth=process_birth(process.value);
    if(!birth||WaitForSingleObject(process.value,0)!=WAIT_TIMEOUT)return false;
    std::wstring image(path, size);
    const auto slash = image.find_last_of(L"\\/");
    const std::wstring name = (slash == std::wstring::npos ? image : image.substr(slash + 1));
    const auto parent = root.find_last_of(L'\\');
    if (parent == std::wstring::npos || slash == std::wstring::npos ||
        _wcsicmp(root.c_str() + parent + 1, L"tvled-qa") != 0) return false;
    // The requester must be the actual parent process and the executable
    // directly next to the tvled-qa directory, not any matching descendant.
    return _wcsicmp(root.substr(0, parent).c_str(), image.substr(0, slash).c_str()) == 0 &&
        (_wcsicmp(name.c_str(), L"yuplayer.exe") == 0 || _wcsicmp(name.c_str(), L"yu_player.exe") == 0);
}

bool no_known_player(DWORD requester) {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot.ok()) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    const wchar_t* blocked[] = {
        L"YUPlayer.exe", L"yu_player.exe", L"mpv.exe", L"vlc.exe", L"kodi.exe",
        L"PotPlayerMini64.exe", L"ffplay.exe", L"mpc-hc64.exe", L"mpc-be64.exe",
        L"windows-tvled-hdmi-v77-film-live.exe", L"windows-tvled-hdmi-v77-film-review.exe",
        L"windows-tvled-hdmi-v76-film-live.exe", L"windows-tvled-hdmi-v75-film-live.exe",
        L"windows-tvled-hdmi-v74-live.exe"
    };
    for (BOOL more = Process32FirstW(snapshot.value, &entry); more; more = Process32NextW(snapshot.value, &entry)) {
        if (entry.th32ProcessID == requester) continue;
        for (const auto* name : blocked)
            if (_wcsicmp(entry.szExeFile, name) == 0) return false;
    }
    return GetLastError() == ERROR_NO_MORE_FILES;
}

struct FilmLock {
    std::wstring path;
    std::vector<Handle> parents;
    Handle file;
    BY_HANDLE_FILE_INFORMATION original{};
    bool open(const wchar_t* input) {
        if (!input) return false;
        path = input;
        if (path.size() < 4 || path.size() >= 32760 || !std::iswalpha(path[0]) || path[1] != L':' ||
            path[2] != L'\\' || path.find(L':', 2) != std::wstring::npos ||
            path.find(L'/') != std::wstring::npos ||
            path.find_first_of(L"\"\r\n") != std::wstring::npos || path.back() == L'\\') return false;
        for (wchar_t ch : path) if (ch < 32) return false;
        const auto dot = path.find_last_of(L'.');
        if (dot == std::wstring::npos) return false;
        const std::wstring ext = path.substr(dot);
        if (_wcsicmp(ext.c_str(), L".mkv") && _wcsicmp(ext.c_str(), L".mp4") &&
            _wcsicmp(ext.c_str(), L".m2ts")) return false;
        wchar_t canonical[32768]{};
        const DWORD count = GetFullPathNameW(path.c_str(), 32768, canonical, nullptr);
        if (!count || count >= 32768 || _wcsicmp(path.c_str(), canonical) != 0) return false;
        const std::wstring drive = path.substr(0, 3);
        const UINT kind = GetDriveTypeW(drive.c_str());
        if (kind != DRIVE_FIXED && kind != DRIVE_REMOVABLE && kind != DRIVE_CDROM) return false;
        for (size_t start = 3; start < path.size();) {
            const size_t end = path.find(L'\\', start);
            const std::wstring segment = path.substr(start, end == std::wstring::npos ? end : end - start);
            if (segment.empty() || segment == L"." || segment == L".." ||
                segment.back() == L'.' || segment.back() == L' ') return false;
            if (end == std::wstring::npos) break;
            const std::wstring directory = path.substr(0, end);
            Handle handle(CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if (!handle.ok() || !GetFileInformationByHandle(handle.value, &info) ||
                !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
            parents.emplace_back(std::move(handle));
            start = end + 1;
        }
        file = Handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        wchar_t physical[32768]{};
        const std::wstring expected = L"\\\\?\\" + path;
        const DWORD physical_count = file.ok()
            ? GetFinalPathNameByHandleW(file.value, physical, 32768, FILE_NAME_NORMALIZED) : 0;
        return file.ok() && GetFileType(file.value) == FILE_TYPE_DISK && physical_count &&
            physical_count < 32768 && _wcsicmp(expected.c_str(), physical) == 0 &&
            GetFileInformationByHandle(file.value, &original) &&
            (original.nFileSizeHigh || original.nFileSizeLow) && !(original.dwFileAttributes &
            (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    }
    bool unchanged() const {
        BY_HANDLE_FILE_INFORMATION info{};
        return file.ok() && unchanged_handle() &&
            GetFileInformationByHandle(file.value, &info) &&
            info.dwVolumeSerialNumber == original.dwVolumeSerialNumber &&
            info.nFileIndexHigh == original.nFileIndexHigh && info.nFileIndexLow == original.nFileIndexLow &&
            info.nFileSizeHigh == original.nFileSizeHigh && info.nFileSizeLow == original.nFileSizeLow &&
            CompareFileTime(&info.ftLastWriteTime, &original.ftLastWriteTime) == 0 &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
    }
    bool unchanged_handle() const {
        wchar_t physical[32768]{};
        const std::wstring expected = L"\\\\?\\" + path;
        const DWORD count = GetFinalPathNameByHandleW(file.value, physical, 32768, FILE_NAME_NORMALIZED);
        return count && count < 32768 && _wcsicmp(expected.c_str(), physical) == 0;
    }
};

bool sony_only() {
    UINT32 path_count = 0, mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) ||
        path_count != 1 || !mode_count || mode_count > 64) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) ||
        path_count != 1 || !(paths[0].flags & DISPLAYCONFIG_PATH_ACTIVE) ||
        paths[0].targetInfo.outputTechnology != DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI) return false;
    DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = paths[0].targetInfo.adapterId;
    name.header.id = paths[0].targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return false;
    return _wcsnicmp(name.monitorFriendlyDeviceName, L"SONY TV", 7) == 0;
}

struct NvSession {
    NvAPI_Status status=NvAPI_Initialize();
    NvSession()=default;
    NvSession(const NvSession&)=delete;
    NvSession& operator=(const NvSession&)=delete;
    ~NvSession(){if (ok()) NvAPI_Unload();}
    bool ok() const { return status==NVAPI_OK; }
};
// A missing independent process/session-bound authority is not replaceable
// by a mock receipt. No live path mints this proof in this build.
struct NativeAuthority {
    bool independent_process_verified{};
    bool operator_ready() const {return independent_process_verified;}
};
struct RealDevice {
    Trace& trace;
    NvSession nv{};
    NativeAuthority authority{}; // deliberately unissued in this build
    LUID adapter{};
    DWORD source{};
    DWORD target{};
    NvU32 display{};
    bool configured{};
    NV_TIMING public_timing{};
    bool timing_ready{};

    uint64_t now() const { return GetTickCount64(); }
    bool intent(Action action) {
        return trace.line("native intent action=%s", name(action)) && FlushFileBuffers(trace.file.value);
    }
    bool receipt(Action action, int status) {
        return trace.line("native receipt action=%s api_status=%d readback_is_authority=1", name(action), status) && FlushFileBuffers(trace.file.value);
    }
    void wait(unsigned milliseconds) { Sleep(milliseconds); }
    bool ready(Action action) {
        if (!configured || !nv.ok() || !authority.operator_ready()) return false;
        if (action == Action::trial) {
            NV_TIMING_INPUT query{};
            query.version = NV_TIMING_INPUT_VER;
            query.type = NV_TIMING_OVERRIDE_CURRENT;
            NV_TIMING timing{};
            if (NvAPI_DISP_GetTiming(display, &query, &timing) != NVAPI_OK) return false;
            if (timing.HVisible != 3840 || timing.VVisible != 2160 || timing.HTotal != 5500 ||
                timing.VTotal != 2250 || timing.HFrontPorch != 1276 || timing.VFrontPorch != 8 ||
                timing.HSyncWidth != 88 || timing.VSyncWidth != 10 || timing.HBorder ||
                timing.VBorder || timing.HSyncPol || timing.VSyncPol || timing.interlaced ||
                timing.pclk != 29670 || timing.etc.rrx1k != 23976 || timing.etc.rr != 24 ||
                timing.etc.aspect != 0x100009u || timing.etc.rep != 1) return false;
            // Reuse the public GET result byte-for-byte. Never invent private tag bits.
            public_timing = timing;
            timing_ready = true;
            return trace.line("public_get_timing width=3840 height=2160 rr_uHz=23976 aspect=0x100009 repetition=1");
        }
        if (action == Action::off || action == Action::enter) {
            NV_HDR_COLOR_DATA current{};
            current.version = NV_HDR_COLOR_DATA_VER;
            current.cmd = NV_HDR_CMD_GET;
            return NvAPI_Disp_HdrColorControl(display, &current) == NVAPI_OK &&
                ((action == Action::enter && current.hdrMode == NV_HDR_MODE_OFF) ||
                 (action == Action::off && current.hdrMode == NV_HDR_MODE_DOLBY_VISION));
        }
        return true;
    }
    int apply(Action action) {
        if (!configured || !nv.ok() || !authority.operator_ready()) return ERROR_INVALID_STATE;
        switch (action) {
        case Action::hdr_down:
        case Action::hdr_up: {
            DISPLAYCONFIG_SET_HDR_STATE request{};
            request.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE;
            request.header.size = sizeof(request);
            request.header.adapterId = adapter;
            request.header.id = target;
            request.enableHdr = action == Action::hdr_up ? 1 : 0;
            return static_cast<int>(DisplayConfigSetDeviceInfo(&request.header));
        }
        case Action::trial: {
            if (!timing_ready) return NVAPI_INVALID_ARGUMENT;
            timing_ready = false;
            NV_CUSTOM_DISPLAY custom{};
            custom.version = NV_CUSTOM_DISPLAY_VER;
            custom.width = 3840;
            custom.height = 2160;
            custom.depth = 32;
            custom.colorFormat = NV_FORMAT_A8R8G8B8;
            custom.srcPartition = {0.0f, 0.0f, 1.0f, 1.0f};
            custom.xRatio = 1.0f;
            custom.yRatio = 1.0f;
            custom.timing = public_timing;
            NvU32 ids[] = {display};
            return NvAPI_DISP_TryCustomDisplay(ids, 1, &custom);
        }
        case Action::enter:
        case Action::off: {
            NV_HDR_COLOR_DATA request{};
            request.version = NV_HDR_COLOR_DATA_VER;
            request.cmd = NV_HDR_CMD_SET;
            request.hdrMode = action == Action::enter ? NV_HDR_MODE_DOLBY_VISION : NV_HDR_MODE_OFF;
            if (action == Action::enter) {
                request.hdrColorFormat = NV_COLOR_FORMAT_RGB;
                request.hdrDynamicRange = NV_DYNAMIC_RANGE_VESA;
                request.hdrBpc = NV_BPC_8;
            }
            return NvAPI_Disp_HdrColorControl(display, &request);
        }
        case Action::revert: {
            NvU32 ids[] = {display};
            return NvAPI_DISP_RevertCustomDisplayTrial(ids, 1);
        }
        }
        return ERROR_INVALID_FUNCTION;
    }
    HdmiLinkState read() {
        if (!nv.ok()) return {};
        const auto result = obs::capture(true);
        return result.link.stable_target ? result.link : HdmiLinkState{};
    }
    bool configure(const HdmiLinkState& baseline) {
        if (!baseline.identity.known()) return false;
        const auto& id = *baseline.identity.value;
        adapter.HighPart = static_cast<LONG>(id.adapter_hi);
        adapter.LowPart = id.adapter_lo;
        source = id.source_id;
        target = id.target_id;
        display = id.nv_id;
        configured = endpoint_id_valid(id) && nv.ok();
        return configured;
    }
};

bool dolby_capability(const HdmiLinkState& baseline, const NvSession& session) {
    if (!baseline.identity.known() || !session.ok()) return false;
    NV_HDR_CAPABILITIES caps{};
    caps.version = NV_HDR_CAPABILITIES_VER;
    const NvAPI_Status status = NvAPI_Disp_GetHdrCapabilities(baseline.identity.value->nv_id, &caps);
    // The NvSession remains initialized until all operations finish.
    return status == NVAPI_OK && caps.isDolbyVisionSupported &&
        (caps.dv_static_metadata.VSVDB_version < 2 ||
         caps.dv_static_metadata.interface_supported_by_sink >= 2);
}

Handle create_job() {
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    if (!job.ok() || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation,
                                               &limits, sizeof(limits))) return {};
    return job;
}

struct Child {
    Handle process;
    Handle thread;
    Handle job;
    DWORD pid{};
    uint64_t birth{};
    bool assigned{};
    bool alive() const {
        return process.ok() && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT;
    }
    bool exited() const {
        return process.ok() && WaitForSingleObject(process.value,0)==WAIT_OBJECT_0;
    }
    bool terminate() {
        if (exited()) return true;
        if (!process.ok()) return false;
        if (assigned && job.ok()) TerminateJobObject(job.value,2);
        else TerminateProcess(process.value,2);
        if (WaitForSingleObject(process.value,800)==WAIT_OBJECT_0) return true;
        TerminateProcess(process.value,2);
        return WaitForSingleObject(process.value,1200)==WAIT_OBJECT_0;
    }
};

uint64_t process_birth(HANDLE process) {
    FILETIME created{},exited{},kernel{},user{};
    if (!GetProcessTimes(process,&created,&exited,&kernel,&user)) return 0;
    return (uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;
}

Handle null_output() {
    SECURITY_ATTRIBUTES access{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    return Handle(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &access,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
}

bool create_suspended(const std::wstring& root, const std::wstring& application,
                      const std::wstring& command, Child& child, bool assign_job) {
    Handle nulls = null_output();
    if (!nulls.ok() || command.size() >= 32700) return false;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nulls.value;
    startup.hStdOutput = nulls.value;
    startup.hStdError = nulls.value;
    PROCESS_INFORMATION info{};
    wchar_t old_path[32768]{}, system[32768]{}, windows[32768]{};
    const DWORD old_size = GetEnvironmentVariableW(
        L"PATH", old_path, static_cast<DWORD>(sizeof(old_path) / sizeof(old_path[0])));
    if (old_size >= sizeof(old_path) / sizeof(old_path[0]) ||
        !GetSystemDirectoryW(system, 32768) || !GetWindowsDirectoryW(windows, 32768)) return false;
    const std::wstring restricted = root + L"\\win-dv-sony-hdr-sdk\\bin;" +
        system + L";" + windows;
    if (!SetEnvironmentVariableW(L"PATH", restricted.c_str())) return false;
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');
    const BOOL launched = CreateProcessW(application.c_str(), mutable_command.data(), nullptr, nullptr,
                                         TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                         root.c_str(), &startup, &info);
    const DWORD launch_error = GetLastError();
    SetEnvironmentVariableW(L"PATH", old_size ? old_path : nullptr);
    if (!launched) {
        SetLastError(launch_error);
        return false;
    }
    child.process = Handle(info.hProcess);
    child.thread = Handle(info.hThread);
    child.pid = info.dwProcessId;
    child.birth=process_birth(child.process.value);
    if (!child.birth) { child.terminate(); return false; }
    if (assign_job) {
        child.job = create_job();
        if (!child.job.ok() || !AssignProcessToJobObject(child.job.value, child.process.value)) {
            child.terminate();
            return false;
        }
    }
    if (assign_job) child.assigned=true;
    if (ResumeThread(child.thread.value) == static_cast<DWORD>(-1)) {
        child.terminate();
        return false;
    }
    return true;
}

bool film_probe(const std::wstring& root, const std::wstring& child_path,
                const std::wstring& film) {
    Child child;
    const std::wstring command = quote(child_path) + L" --film-probe " + quote(film);
    if (!create_suspended(root, child_path, command, child, true)) return false;
    if (WaitForSingleObject(child.process.value, 12000) != WAIT_OBJECT_0) {
        child.terminate();
        return false;
    }
    DWORD code = 1;
    return GetExitCodeProcess(child.process.value, &code) && code == 0;
}

Handle pipe_event() {
    return Handle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
}
// A timed-out overlapped operation may still hold references to the stack
// buffer/event. Cancel then drain before destroying any associated storage.
bool complete_io(HANDLE pipe,OVERLAPPED& overlap,uint64_t until,DWORD& count) {
    const auto now=GetTickCount64();
    const DWORD wait=until>now?static_cast<DWORD>(std::min<uint64_t>(until-now,MAXDWORD-1)):0;
    if (WaitForSingleObject(overlap.hEvent,wait)==WAIT_OBJECT_0)
        return GetOverlappedResult(pipe,&overlap,&count,FALSE)!=FALSE;
    CancelIoEx(pipe,&overlap);
    DWORD drained{};
    // The local named-pipe IRP must reach a terminal state; no callback can
    // retain the OVERLAPPED/event afterwards. This is not an HDMI timeout.
    GetOverlappedResult(pipe,&overlap,&drained,TRUE);
    return false;
}
bool pipe_send(HANDLE pipe,const std::string& line,uint64_t until) {
    if (line.empty() || line.size()>1023 || GetTickCount64()>=until) return false;
    const std::string bytes=line+"\n";
    Handle event=pipe_event();
    if (pipe==INVALID_HANDLE_VALUE || !event.ok()) return false;
    OVERLAPPED overlap{};overlap.hEvent=event.value;
    DWORD written{};
    if (!WriteFile(pipe,bytes.data(),static_cast<DWORD>(bytes.size()),&written,&overlap)) {
        if (GetLastError()!=ERROR_IO_PENDING || !complete_io(pipe,overlap,until,written)) return false;
    }
    return written==bytes.size() && GetTickCount64()<until;
}
enum class ReadResult { line, timeout, failure };
struct PipeReader {
    std::string pending;
    bool malformed{};
    ReadResult read(HANDLE pipe,const Child& child,std::string& out,uint64_t until) {
        out.clear();
        while (GetTickCount64()<until) {
            if (malformed) return ReadResult::failure;
            const auto nl=pending.find('\n');
            if (nl!=std::string::npos) {
                out=pending.substr(0,nl); pending.erase(0,nl+1);
                return out.empty()?ReadResult::failure:ReadResult::line;
            }
            DWORD available{};
            if (!PeekNamedPipe(pipe,nullptr,0,nullptr,&available,nullptr)) return ReadResult::failure;
            if (!available) {
                if (!child.alive()) return ReadResult::failure;
                Sleep(5);continue;
            }
            char buf[256]{};
            Handle event=pipe_event();
            if (!event.ok()) return ReadResult::failure;
            OVERLAPPED overlap{};overlap.hEvent=event.value;
            DWORD count{};
            const DWORD request=std::min<DWORD>(available,sizeof(buf));
            if (!ReadFile(pipe,buf,request,&count,&overlap)) {
                if (GetLastError()!=ERROR_IO_PENDING || !complete_io(pipe,overlap,until,count))
                    return ReadResult::failure;
            }
            if (!count || count>request) return ReadResult::failure;
            for (DWORD i=0;i<count;++i) {
                const char ch=buf[i];
                if (ch!='\n' && (ch<' '||ch>'~')) malformed=true;
                pending.push_back(ch);
            }
            // preserve fragmented and coalesced lines; enforce per-record limit
            size_t start=0;
            for(size_t i=0;i<pending.size();++i) {
                if (i-start>1023) malformed=true;
                if (pending[i]=='\n') start=i+1;
            }
        }
        return ReadResult::timeout;
    }
};
bool connect_pipe(HANDLE pipe,const Child& child,uint64_t until) {
    Handle event=pipe_event();
    if (!event.ok()) return false;
    OVERLAPPED overlap{};overlap.hEvent=event.value;
    BOOL connected=ConnectNamedPipe(pipe,&overlap);
    if (!connected) {
        const auto error=GetLastError();
        if (error==ERROR_IO_PENDING) {
            DWORD count{};
            connected=complete_io(pipe,overlap,until,count)?TRUE:FALSE;
        } else connected=error==ERROR_PIPE_CONNECTED?TRUE:FALSE;
    }
    ULONG client{};
    return connected && GetTickCount64()<until && child.alive() &&
        GetNamedPipeClientProcessId(pipe,&client) && client==child.pid &&
        process_birth(child.process.value)==child.birth;
}
std::string attempt_id(int argc,wchar_t** argv) {
    if(argc!=7||std::wcscmp(argv[1],L"--app-supervise-v8-film")||
        std::wcscmp(argv[3],L"--requester-pid")||std::wcscmp(argv[5],L"--attempt-id")) return {};
    const auto id=narrow_ascii(argv[6]);
    if(id.size()!=32||id.find_first_not_of("0123456789abcdef")!=std::string::npos) return {};
    return id;
}
} // namespace native_guard

// Compiled even in the offline candidate, but unreachable from the ordinary
// CLI. No environment variable or persistent preference may arm this build.
int tvled_v8_supervise(int argc, wchar_t** argv) {
    using namespace native_guard;
    const std::string attempt=attempt_id(argc,argv);
    if (attempt.empty() || !argv[2] || !argv[4]) return 64;
    wchar_t* end = nullptr;
    const unsigned long pid = std::wcstoul(argv[4], &end, 10);
    if (!pid || !end || *end) return 64;
    const std::wstring root = module_root();
    const std::string id = random_id();
    if (root.empty() || id.size() != 32) return 64;
    Trace trace;
    if (!trace.open(root, id)) {
        std::puts("native status: guard_integrity_failed");
        std::printf("native attempt: %s lease=NONE\n",attempt.c_str());
        return 64;
    }
    std::printf("native transcript: %s\n", trace.basename.c_str());
    std::fflush(stdout);
    bool touched=false,restore_verified=false;
    auto finish = [&](const char* status, int code) {
        trace.line("native status=%s rc=%d", status, code);
        std::printf("native status: %s\n", status);
        std::printf("native attempt: %s lease=%s\n",attempt.c_str(),
                    code==4?"UNKNOWN":!touched?"NONE":restore_verified?"RESTORED":"UNKNOWN");
        std::fflush(stdout);
        return code;
    };
    FilmLock film;
    uint64_t requester_birth{};
    if(!requester_ok(static_cast<DWORD>(pid),root,requester_birth)||
       !requester_hidden(static_cast<DWORD>(pid),requester_birth)) return finish("requester_rejected",3);
    auto app_hidden=[&](){return requester_hidden(static_cast<DWORD>(pid),requester_birth);};
    if (!film.open(argv[2])) return finish("source_rejected", 3);
    if (!artifacts(root)) return finish("guard_integrity_failed", 64);
    const std::wstring child_path = root + L"\\windows-tvled-hdmi-v8-film-live.exe";
    if (!film_probe(root, child_path, film.path)) return finish("source_probe_rejected", 3);
    if (!film.unchanged() || !no_known_player(static_cast<DWORD>(pid)) || !sony_only())
        return finish("guard_preflight_rejected", 3);
    // Serialize cooperating guards in this Windows session. This is not
    // global ownership of NVIDIA state; P6.2 still requires independent actors.
    Handle owner_lock(CreateMutexW(nullptr,TRUE,L"Local\\YUPlayer.TVled.V8.Owner"));
    if (!owner_lock.ok() || GetLastError()==ERROR_ALREADY_EXISTS)
        return finish("guard_preflight_rejected",3);
    RealDevice device{trace};
    const auto captured = device.read();
    if (!captured.stable_target || !profile(captured, State::original_hdr) ||
        !device.configure(captured) || !dolby_capability(captured,device.nv) || !sony_only() ||
        !film.unchanged()) return finish("baseline_rejected", 3);

    const std::string nonce = id;
    const std::string identity = [&]() {
        const auto& v = *captured.identity.value;
        char buffer[256]{};
        std::snprintf(buffer, sizeof(buffer), "%08X %08X %u %u %u %s",
                      static_cast<unsigned>(v.adapter_hi), static_cast<unsigned>(v.adapter_lo),
                      v.source_id, v.target_id, v.nv_id, v.gdi.c_str());
        return std::string(buffer);
    }();
    // No real independent observer/sentinel journal binding has been
    // established. Audit builds link this design but do not dispatch it.
    if (!device.authority.operator_ready()) {
        trace.line("P6.1/P6.2 native independent authority unavailable; no writes");
        return finish("physical_output_disabled",64);
    }
    Child child;
    Handle pipe;
    const std::string pipe_name="\\\\.\\pipe\\yu-tvled-guard-"+nonce;
    pipe=Handle(CreateNamedPipeW(widen(pipe_name).c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,4096,4096,0,nullptr));
    if (!pipe.ok()) return finish("guard_preflight_rejected",3);
    const std::wstring shader=root+L"\\tvled-hdmi-carrier.hlsl";
    const uint64_t guard_birth=process_birth(GetCurrentProcess());
    if(!guard_birth)return finish("guard_preflight_rejected",3);
    const std::wstring command=quote(child_path)+L" --guarded-film "+quote(shader)+L" "+
        quote(film.path)+L" --guard-pipe "+widen(pipe_name)+L" --nonce "+widen(nonce)+
        L" --guard-pid "+std::to_wstring(GetCurrentProcessId())+L" --guard-birth "+std::to_wstring(guard_birth);
    if(!create_suspended(root,child_path,command,child,true)) {
        if(child.process.ok()&&!child.exited()&&!child.terminate())trace.line("suspended_child_exit_unproven");
        return finish("guard_preflight_rejected",3);
    }
    PipeReader reader;
    std::string line;
    const uint64_t precheck_until=GetTickCount64()+5000;
    const bool precheck=app_hidden()&&connect_pipe(pipe.value,child,precheck_until)&&
        pipe_send(pipe.value,"PRECHECK "+nonce+" "+identity+" "+std::to_string(precheck_until),precheck_until)&&
        reader.read(pipe.value,child,line,precheck_until)==ReadResult::line&&
        precheck_matches(line,nonce,identity,child.pid,child.birth)&&child.alive()&&
        film.unchanged()&&sony_only()&&app_hidden();
    if(!precheck) {
        if(!child.terminate())trace.line("precheck_child_exit_unproven");
        return finish("guard_preflight_rejected",3);
    }
    const auto fresh=device.read();
    if(!p6::exact_snapshot(captured,fresh)) {
        child.terminate();
        return finish("baseline_rejected",3);
    }
    // The independent owner lease begins only after HDR/source precheck.
    if (GetTickCount64()+2700>=precheck_until) {
        child.terminate();
        return finish("guard_preflight_rejected",3);
    }
    const uint64_t lease_until=GetTickCount64()+15000;
    const uint64_t restore_until=lease_until+8000;
    const uint64_t render_until=lease_until-3000;
    Owner<RealDevice> owner(device,fresh,render_until,restore_until);
    auto action_admission=[&](){
        DWORD queued{};
        return GetTickCount64()<render_until&&app_hidden()&&child.alive()&&
            film.unchanged()&&sony_only()&&reader.pending.empty()&&
            PeekNamedPipe(pipe.value,nullptr,0,nullptr,&queued,nullptr)&&!queued&&
            GetTickCount64()<render_until;
    };
    trace.line("renderer prechecked original_hdr=1 identity_bound=1");
    StopReceipt stop;
    auto shutdown=[&](bool protocol_bad) {
        if (!stop.handshake.received && child.alive()) {
            const uint64_t end=std::min<uint64_t>(restore_until,GetTickCount64()+1300);
            pipe_send(pipe.value,"STOP "+nonce,end);
            while (!stop.handshake.received && child.alive() && GetTickCount64()<end) {
                const auto r=reader.read(pipe.value,child,line,end);
                if(r!=ReadResult::line)break;
                if(stop.receive(line,nonce))break;
                protocol_bad=true;
            }
        }
        StopProof proof=child.exited()?StopProof::process_exited:stop.proof();
        if (protocol_bad || proof==StopProof::none) {
            proof=child.terminate()?StopProof::process_exited:StopProof::none;
        }
        touched=owner.has_touched();
        // Unknown action/receipt or failed process termination only allows
        // read-only diagnosis, never a speculative OFF/revoke.
        restore_verified=owner.rollback(proof);
        const auto diagnostic=restore_verified?Diagnostic::original:owner.diagnose_only();
        trace.line("native shutdown proof=%u touched=%u journal=%u restored=%u diag=%u independent_physical=0",
            static_cast<unsigned>(proof),touched?1:0,owner.journal_count(),
            restore_verified?1:0,static_cast<unsigned>(diagnostic));
        if (restore_verified && child.alive() && stop.proof()==StopProof::protocol_quiesced) {
            const uint64_t end=std::min<uint64_t>(restore_until,GetTickCount64()+1200);
            pipe_send(pipe.value,"DISARMED "+nonce,end);
            while (child.alive()&&GetTickCount64()<end) {
                if(reader.read(pipe.value,child,line,end)!=ReadResult::line)break;
                if(line=="EXIT "+nonce)break;
            }
        }
        const bool exited=child.exited()||child.terminate();
        if(!exited)trace.line("renderer_exit_unproven");
        return restore_verified&&exited&&!protocol_bad&&proof!=StopProof::none;
    };
    const bool ordinary=action_admission()&&owner.prepare();
    touched=owner.has_touched();
    const uint64_t ready_until=lease_until-7000;
    bool ready=false;
    if(ordinary&&pipe_send(pipe.value,"ARM "+nonce+" "+identity+" "+
           std::to_string(lease_until)+" "+std::to_string(restore_until),std::min(ready_until,precheck_until))&&
       reader.read(pipe.value,child,line,ready_until)==ReadResult::line) {
        ready=carrier_ready_matches(line,nonce,identity,precheck,ordinary);
        if(!ready)stop.receive(line,nonce);
    }
    bool play_attempted=false;
    auto final_status=[&](bool restored,bool first_present) {
        const auto submission=submission_proof(stop,play_attempted,first_present);
        trace.line("native submission proof=%u stop_attempted=%llu stop_accepted=%llu stop_unknown=%llu",
            static_cast<unsigned>(submission),static_cast<unsigned long long>(stop.attempted),
            static_cast<unsigned long long>(stop.accepted),static_cast<unsigned long long>(stop.unknown));
        if(!restored||submission==Submission::unknown)return finish("restore_uncertain",4);
        if(!touched && submission==Submission::absent)return finish("guard_preflight_rejected",3);
        return submission==Submission::witnessed?finish("submitted_restored",0):finish("no_submission_restored",5);
    };
    if(!ready) {
        const bool restored=shutdown(false);
        return final_status(restored,false);
    }
    trace.line("CARRIER_READY after SDR prepare");
    const bool active=action_admission()&&owner.trial()&&action_admission()&&owner.enter();
    touched=owner.has_touched();
    bool play_sent=false;
    if(active && action_admission() && owner.live() && action_admission()) {
        play_attempted=true; // timeout/partial write is not proof of no PLAY
        play_sent=pipe_send(pipe.value,"PLAY "+nonce+" 0",render_until);
    }
    if(!play_sent) {
        const bool restored=shutdown(false);
        return final_status(restored,false);
    }
    bool first_present=false,protocol_bad=false;
    while(GetTickCount64()<render_until&&child.alive()) {
        if(!app_hidden()||!owner.live()){protocol_bad=true;break;}
        const auto r=reader.read(pipe.value,child,line,std::min<uint64_t>(render_until,GetTickCount64()+100));
        if(r==ReadResult::timeout)continue;
        if(r==ReadResult::failure){protocol_bad=!child.exited();break;}
        if(line=="FIRST_PRESENT "+nonce&&!first_present){first_present=true;continue;}
        if(stop.receive(line,nonce))break;
        protocol_bad=true;break;
    }
    const bool restored=shutdown(protocol_bad);
    return final_status(restored,first_present);
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wcscmp(argv[1], L"--v8-native-selftest") == 0)
        return tvled_v8_mock_selftest();
    if (argc == 2 && std::wcscmp(argv[1], L"--v8-native-build-info") == 0) {
#if defined(TVLED_V8_ENABLE_MANUAL_GUARD) && TVLED_V8_ENABLE_MANUAL_GUARD == 1
        const char* mode = "guarded";
#else
        const char* mode = "disabled";
#endif
        std::printf("native_output=%s renderer_sha256=%s\n", mode, native_guard::renderer_sha);
        return 0;
    }
#if defined(TVLED_V8_ENABLE_MANUAL_GUARD) && TVLED_V8_ENABLE_MANUAL_GUARD == 1
    return tvled_v8_supervise(argc, argv);
#else
    const std::string attempt=native_guard::attempt_id(argc,argv);
    std::puts("native status: physical_output_disabled");
    if(!attempt.empty())std::printf("native attempt: %s lease=NONE\n",attempt.c_str());
    return 64;
#endif
}
#include "audio.h"
#include <windows.h>
#include <appmodel.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <winrt/base.h>
#include <cwchar>

namespace wave {
namespace {
using winrt::check_hresult;

Source processSource(DWORD pid) {
    winrt::handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid)};
    if (!process) return Source::other;
    wchar_t path[32768];
    DWORD length = ARRAYSIZE(path);
    if (!QueryFullProcessImageNameW(process.get(),0,path,&length)) return Source::other;
    auto leaf = wcsrchr(path,L'\\');
    if (!leaf || _wcsicmp(leaf+1,L"Spotify.exe")) return Source::other;
    wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH+1];
    UINT32 size = ARRAYSIZE(family);
    auto result = GetPackageFamilyName(process.get(),&size,family);
    if (result==APPMODEL_ERROR_NO_PACKAGE) {
        wchar_t expected[32768];
        auto n = ExpandEnvironmentStringsW(L"%APPDATA%\\Spotify\\Spotify.exe",expected,ARRAYSIZE(expected));
        if (n && n<=ARRAYSIZE(expected) && !_wcsicmp(path,expected)) return Source::desktop;
    }
    if (result==ERROR_SUCCESS && !_wcsicmp(family,L"SpotifyAB.SpotifyMusic_zpdnekdrzrea0"))
        return Source::store;
    return Source::other;
}

Audio inspect(ISimpleAudioVolume* volume, std::wstring const& instance) {
    Audio result;
    BOOL muted{};
    check_hresult(volume->GetMasterVolume(&result.level));
    check_hresult(volume->GetMute(&muted));
    result.muted = muted!=FALSE;
    result.instance = instance;
    return result;
}
}

// Never retain a COM volume object across requests or route to endpoint volume.
Audio audioSession(Source source, AudioWrite const* write) noexcept {
    if (source==Source::other) return {};
    try {
        auto devices = winrt::create_instance<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
        winrt::com_ptr<IMMDevice> device;
        check_hresult(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,device.put()));
        winrt::com_ptr<IAudioSessionManager2> manager;
        check_hresult(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,manager.put_void()));
        winrt::com_ptr<IAudioSessionEnumerator> sessions;
        check_hresult(manager->GetSessionEnumerator(sessions.put()));
        int total{};
        check_hresult(sessions->GetCount(&total));
        AudioMatch match;
        winrt::com_ptr<IAudioSessionControl2> selected;
        for (int i=0;i<total;++i) {
            winrt::com_ptr<IAudioSessionControl> entry;
            check_hresult(sessions->GetSession(i,entry.put()));
            auto control = entry.as<IAudioSessionControl2>();
            AudioSessionState state{};
            check_hresult(control->GetState(&state));
            if (state==AudioSessionStateExpired || control->IsSystemSoundsSession()==S_OK) continue;
            DWORD pid{};
            HRESULT hr = control->GetProcessId(&pid);
            check_hresult(hr);
            if (match.consider(source,processSource(pid),false,hr==S_OK)) selected=control;
        }
        if (!match.unique()) return {};
        struct Name {
            LPWSTR value{};
            ~Name() { CoTaskMemFree(value); }
        } name;
        check_hresult(selected->GetSessionInstanceIdentifier(&name.value));
        if (!name.value || !*name.value) return {};
        auto volume = selected.as<ISimpleAudioVolume>();
        auto current = inspect(volume.get(),name.value);
        if (!write) return current;
        if (!write->validFor(current)) return {};
        AudioSessionState state{};
        check_hresult(selected->GetState(&state));
        DWORD pid{};
        if (state==AudioSessionStateExpired || selected->GetProcessId(&pid)!=S_OK ||
            processSource(pid)!=source) return {};
        // Enumeration can race a default-device switch. Never write to the
        // previous endpoint even if its session is still alive.
        winrt::com_ptr<IMMDevice> latest;
        check_hresult(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,latest.put()));
        Name original, now;
        check_hresult(device->GetId(&original.value));
        check_hresult(latest->GetId(&now.value));
        if (!original.value || !now.value || wcscmp(original.value,now.value) ||
            !write->stillSelected()) return {};
        if (write->level) check_hresult(volume->SetMasterVolume(*write->level,nullptr));
        else check_hresult(volume->SetMute(*write->mute,nullptr));
        return inspect(volume.get(),name.value);
    } catch (...) {
        return {}; // Device invalidation, disappearing process or denied COM access.
    }
}
}

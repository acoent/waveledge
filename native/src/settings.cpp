#include "settings.h"
#include <windows.h>
#include <shlobj.h>
#include <winrt/base.h>
#include <charconv>
#include <fstream>

namespace wave {
namespace fs = std::filesystem;
constexpr size_t limit = 16384;
struct Field { const char* name; int Appearance::* value; int low,high; };
constexpr Field visual[]{
    {"overlay.show",&Appearance::floating,0,1},{"overlay.top",&Appearance::top,0,1},
    {"overlay.pass",&Appearance::pass,0,1},{"lyrics.inline",&Appearance::inlineLyrics,0,1},
    {"lyrics.context",&Appearance::context,0,1},{"overlay.x",&Appearance::left,-1000000,1000000},
    {"overlay.y",&Appearance::topY,-1000000,1000000},{"overlay.width",&Appearance::w,280,1600},
    {"overlay.height",&Appearance::h,96,640},{"theme.preset",&Appearance::preset,0,3},
    {"theme.accent",&Appearance::accent,-1,0xffffff},{"theme.family",&Appearance::family,0,2},
    {"lyrics.size",&Appearance::lyricSize,12,320},{"lyrics.align",&Appearance::alignment,0,2},
    {"lyrics.spacing",&Appearance::spacing,2,30},{"overlay.opacity",&Appearance::backdrop,0,100},
    {"player.opacity",&Appearance::playerOpacity,0,100},{"theme.motion",&Appearance::motion,0,3},
    {"theme.reduced",&Appearance::reduced,0,1},{"overlay.lock",&Appearance::locked,0,1},
    {"lyrics.fit",&Appearance::fitToWindow,0,1},
    {"theme.bgStyle",&Appearance::bgStyle,0,2},{"theme.bgIntensity",&Appearance::bgIntensity,0,100},
    {"theme.bgMotion",&Appearance::bgMotion,0,100},{"lyrics.glow",&Appearance::lyricGlow,0,1},
    {"lyrics.glowIntensity",&Appearance::glowIntensity,0,100},
    {"immersive.active",&Appearance::immersive,0,1},{"immersive.x",&Appearance::immersiveX,-1000000,1000000},
    {"immersive.y",&Appearance::immersiveY,-1000000,1000000},{"immersive.width",&Appearance::immersiveW,400,1600},
    {"immersive.height",&Appearance::immersiveH,300,1200},
    {"immersive.fullLyrics",&Appearance::fullLyrics,0,1}
};
constexpr uint64_t kV4VisualMask = (1ull << 19) - 1ull;
constexpr uint64_t kV5VisualMask = (1ull << 20) - 1ull;
constexpr uint64_t kV6VisualMask = (1ull << 21) - 1ull;
constexpr uint64_t kV7VisualMask = (1ull << 26) - 1ull;
constexpr uint64_t kV8VisualMask = (1ull << 31) - 1ull;
constexpr uint64_t kV9VisualMask = (1ull << std::size(visual)) - 1ull;
std::string serialize(Settings s) {
    auto const& l=s.lyrics;
    auto folder=l.directory.u8string();
    auto text="version=9\nplayer.x="+std::to_string(s.x)+"\nplayer.y="+std::to_string(s.y)+
           "\nplayer.closeToTray="+std::to_string(int(s.closeToTray))+
           "\nlyrics.enabled="+std::to_string(int(l.enabled))+
           "\nlyrics.online="+std::to_string(int(l.online))+
           "\nlyrics.folder="+std::string(folder.begin(),folder.end())+"\n";
    for (auto f:visual) text+=std::string(f.name)+"="+std::to_string(s.look.*f.value)+"\n";
    return text;
}

Config parse(std::string_view text) {
    const Config bad{{},Load::corrupt}, preserve{{},Load::protectedFile};
    if (text.size()>limit) return preserve;
    int version{}, x{}, y{}, tray{};
    int enabled{}, online{}, offset{};
    std::filesystem::path directory;
    Appearance look;
    uint64_t seen{},fields{};
    while (!text.empty()) {
        auto end=text.find('\n');
        auto line=text.substr(0,end);
        text.remove_prefix(end==text.npos ? text.size() : end+1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        auto split=line.find('=');
        if (split==line.npos || split==0) return bad;
        auto key=line.substr(0,split);
        auto value=line.substr(split+1);
        if (value.empty() && key!="lyrics.folder") return bad;
        unsigned bit = key=="version"?1:key=="player.x"?2:key=="player.y"?4:key=="player.closeToTray"?8:
            key=="lyrics.enabled"?16:key=="lyrics.online"?32:key=="lyrics.offset"?64:key=="lyrics.folder"?128:0;
        if (!bit) {
            size_t i=0;
            while (i<std::size(visual) && key!=visual[i].name) ++i;
            if (i==std::size(visual)) return preserve;
            if (fields&(1ull<<i)) return bad;
            fields|=1ull<<i;
            auto f=visual[i];
            int& number=look.*f.value;
            auto endPtr=value.data()+value.size();
            auto parsed=std::from_chars(value.data(),endPtr,number);
            if (parsed.ec!=std::errc{} || parsed.ptr!=endPtr || number<f.low || number>f.high) return bad;
            continue;
        }
        if (seen&bit) return bad;
        seen |= bit;
        if (bit==128) {
            if (!value.empty()) {
                if (value.find('\0')!=value.npos || value.find('\r')!=value.npos ||
                    !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),nullptr,0)) return bad;
                directory=std::u8string(value.begin(),value.end());
                if (!directory.is_absolute()) return bad;
            }
            continue;
        }
        int& dest=bit==1?version:bit==2?x:bit==4?y:bit==8?tray:bit==16?enabled:bit==32?online:offset;
        auto last=value.data()+value.size();
        auto result=std::from_chars(value.data(),last,dest);
        if (result.ec!=std::errc{} || result.ptr!=last) return bad;
        if (bit==1 && version>9) return preserve;
    }
    if (version==4) {
        if (fields!=kV4VisualMask) return bad;
        look.locked=look.pass?1:0;
        look.fitToWindow=0;
    } else if (version==5) {
        if (fields!=kV5VisualMask) return bad;
        look.fitToWindow=0;
    } else if (version==6) {
        if (fields!=kV6VisualMask) return bad;
    } else if (version==7) {
        if (fields!=kV7VisualMask) return bad;
    } else if (fields!=(version==9?kV9VisualMask:version==8?kV8VisualMask:0ull)) return bad;
    if (!((seen==15 && version==1) || (seen==255 && version==2) || (seen==191 && (version>=3 && version<=9))) ||
        enabled<0 || enabled>1 || online<0 || online>1 || offset < -60000 || offset>60000 || tray<0 || tray>1 ||
        x < -1000000 || x>1000000 || y < -1000000 || y>1000000) return bad;
    // Legacy configurations accepted 0–19 but Windows always showed at least 20%.
    look.playerOpacity=std::max(20,look.playerOpacity);
    return {{x,y,tray==1,{enabled==1,online==1,directory},look},Load::valid};
}

fs::path settingsPath() noexcept {
    try {
        struct Folder { PWSTR value{}; ~Folder(){CoTaskMemFree(value);} } folder;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&folder.value)))
            return fs::path(folder.value)/L"Waveledge"/L"settings.ini";
    } catch (...) {}
    return {};
}

namespace {
Config readFile(fs::path const& path) {
    if (!fs::exists(path)) return {};
    auto size=fs::file_size(path);
    if (size>limit) return {{},Load::protectedFile};
    std::string data(size_t(size),'\0');
    std::ifstream input(path,std::ios::binary);
    if (!input.read(data.data(),std::streamsize(size))) return {{},Load::protectedFile};
    return parse(data);
}

bool replace(fs::path const& path,std::string const& text) {
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,name,40)) return false;
    auto tmp=path.parent_path()/name;
    HANDLE raw=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (raw==INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    bool ok=WriteFile(raw,text.data(),DWORD(text.size()),&written,nullptr) &&
        written==text.size() && FlushFileBuffers(raw);
    if (!CloseHandle(raw)) ok=false;
    if (ok && MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}
fs::path backup(fs::path path) { return path+=L".bak"; }
}

Config loadSettings(fs::path const& path) noexcept {
    try {
        if (!path.empty()) {
            auto config=readFile(path);
            if (config.status==Load::valid || config.status==Load::protectedFile) return config;
            auto prior=readFile(backup(path));
            if (prior.status==Load::valid) {
                prior.values.lyrics.online=false; // never revive revoked consent from a backup
                return {prior.values,Load::recovered};
            }
            return config;
        }
    } catch (...) {}
    return {{},Load::protectedFile};
}

bool saveSettings(fs::path const& path,Settings settings) noexcept {
    try {
        auto text=serialize(settings);
        if (path.empty() || parse(text).status!=Load::valid) return false;
        fs::create_directories(path.parent_path());
        auto old=readFile(path);
        if (old.status==Load::protectedFile) return false;
        auto prior=readFile(backup(path));
        if (old.status==Load::valid && old.values!=settings &&
            prior.status!=Load::protectedFile && !replace(backup(path),serialize(old.values))) return false;
        if ((old.status!=Load::valid || old.values!=settings) && !replace(path,text)) return false;
        // A fresh installation also needs a recovery copy before the next move.
        if (old.status!=Load::valid || old.values==settings) {
            if (prior.status==Load::missing || prior.status==Load::corrupt)
                return replace(backup(path),text);
        }
        return true;
    } catch (...) { return false; }
}
void adoptIndependentAmbientMotion(std::filesystem::path const& path,Config& config) noexcept {
    if (path.empty() || config.status==Load::corrupt || config.status==Load::protectedFile) return;
    try {
        auto marker=path;
        marker.replace_filename(L"ambient-motion-2.1");
        std::error_code error;
        if (std::filesystem::exists(marker,error) || error) return;
        if (config.status!=Load::missing && config.values.look.motion==0 && config.values.look.bgMotion!=0) {
            auto still=config.values;
            still.look.bgMotion=0;
            if (!saveSettings(path,still)) return;
            config.values=still;
        }
        std::filesystem::create_directories(marker.parent_path(),error);
        FILE* file{};
        if (!_wfopen_s(&file,marker.c_str(),L"wb") && file) fclose(file);
    } catch (...) {}
}
}

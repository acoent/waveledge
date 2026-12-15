// Explicit opt-in only. No media APIs, dynamic track arguments or payload logging.
#include "wave/lyrics/lrclib_provider.h"
#include <cstdio>
using namespace wave::lyrics;
struct Probe : IHttpTransport {
    WinHttpTransport http;
    HttpResponse get(HttpRequest const& request,std::stop_token token) override {
        auto r=http.get(request,token);
        printf("HTTP %d bytes=%zu error=%s\n",r.status_code,r.body.size(),r.error_message.c_str());
        return r;
    }
};
int main(int argc,char** argv) {
    if (argc!=2 || std::string_view(argv[1])!="--online") return 2;
    LyricsRequest request;
    request.track={1,1,"Never Gonna Give You Up","Rick Astley","Whenever You Need Somebody",
                   Timestamp{213000}};
    request.timeout=std::chrono::seconds{12};
    LrcLibProvider provider({},std::make_shared<Probe>());
    auto r=provider.fetch(request,{});
    printf("matched=%d synced=%d code=%d\n",r.has_lyrics(),r.status==LyricsStatus::synced,int(r.error.code));
    return r.has_lyrics()?0:1;
}

#include "reader.h"
#include "document.h"
#include "check.h"
#include "mp4.h"
#include <fstream>

int main() {
    std::ifstream input("fixtures/playback.mp4",std::ios::binary);
    std::string clip((std::istreambuf_iterator<char>(input)),{});
    CHECK(clip.size()==2811 && sbl::playable_mp4(clip));
    CHECK(!sbl::playable_mp4("#EXTM3U\nsegment.ts"));
    CHECK(!sbl::playable_mp4(std::string_view(clip).substr(0,clip.size()-1)));
    auto external=clip;
    auto ref=external.find("url ");
    CHECK(ref!=external.npos);
    external[ref+7]=0;
    CHECK(!sbl::playable_mp4(external));
    auto large=clip;
    auto avc=large.find("avc1",32);
    CHECK(avc!=large.npos);
    large[avc+28]=0x7f;
    CHECK(!sbl::playable_mp4(large));
    const auto config=clip.find("avcC"), media=clip.find("mdat"), chunks=clip.find("stco");
    CHECK(config!=clip.npos && media!=clip.npos && chunks!=clip.npos);
    auto reject=[&](size_t offset,unsigned char value) {
        auto changed=clip;
        changed[offset]=static_cast<char>(value);
        CHECK(!sbl::playable_mp4(changed));
    };
    reject(avc+29,159); // sample entry disagrees with SPS
    reject(avc+3,'3'); // avc3 permits in-band parameter changes
    reject(config+9,0xe2); // unexpected second SPS
    reject(config+11,3); // truncated SPS
    reject(config+18,0); // change SPS macroblock width without changing sample entry
    // A cropped 1936x96 coded frame can still advertise a matching 160x96 visible rectangle.
    auto cropped=[&](unsigned cols) {
        std::string bits;
        auto ue=[&](unsigned value) {
            std::string code;
            for (++value;value;value>>=1) code.insert(code.begin(),(value&1) ? '1' : '0');
            bits+=std::string(code.size()-1,'0')+code;
        };
        ue(0); ue(1); ue(0); ue(0); bits+="00"; // High profile, 4:2:0, 8-bit
        ue(0); ue(2); ue(1); bits+='0'; ue(cols-1); ue(5); bits+="111";
        ue(0); ue((cols-10)*8); ue(0); ue(0); bits+="01";
        auto changed=clip;
        for (size_t i=0;i<20;++i) {
            unsigned byte=0;
            for (size_t j=0;j<8;++j) byte=2*byte+(8*i+j<bits.size() && bits[8*i+j]=='1');
            changed[config+16+i]=static_cast<char>(byte);
        }
        return sbl::playable_mp4(changed);
    };
    CHECK(cropped(11) && !cropped(121));
    auto embedded=clip;
    embedded.replace(media+18,4,"\0\0\1\x67",4);
    CHECK(!sbl::playable_mp4(embedded));
    reject(media+8,0x67); // replace SEI with in-band SPS
    reject(media+8,0x68);
    reject(media+4,0xff); // NAL exceeds its sample
    reject(chunks+15,0); // chunk starts outside mdat
    reject(clip.find("stsz")+15,0);
    auto malformed=clip;
    malformed.replace(malformed.find("moov")-4,4,"\0\0\0\x03",4);
    CHECK(!sbl::playable_mp4(malformed));
    sbl::PageData data;
    sbl::Reader page;
    page.resize(520,340);
    const auto doc = sbl::parse_document("<video muted controls src='/clip.mp4'><source src='wrong.mp4'></video>");
    CHECK(doc.resources.empty());
    CHECK(page.load_page(doc.markup,data,16));
    CHECK(page.focus_next(false));
    page.activate();
    const auto direct=page.take_action();
    CHECK(direct.video && direct.href=="/clip.mp4" && direct.muted && !direct.loop);
    CHECK(page.take_image_requests().empty());
    CHECK(page.load_page("<form action='/error'><video data-sbl='8' style='display:block;width:200px;height:60px'>"
                         "<source src='skip.m3u8' type='application/x-mpegURL'>"
                         "<source src='ok.mp4?a=1&amp;b=2' type='VIDEO/MP4; codecs=avc1'></video></form>",data,16));
    page.mouse(WM_LBUTTONDOWN,20,20);
    page.mouse(WM_LBUTTONUP,20,20);
    auto action=page.take_action();
    CHECK(action.video && action.href=="ok.mp4?a=1&b=2" && action.method.empty() && action.node==8);
    auto events=page.take_events();
    CHECK(events.size()==1 && events.front().first==8 && events.front().second=="click");
    CHECK(page.load_page("<video data-sbl='8' muted loop src='changed.mp4'></video>",data,16,true));
    CHECK(page.refresh_video(action) && action.href=="changed.mp4" && action.muted && action.loop);
    CHECK(page.load_page("<video data-sbl='8'><source src='new.mp4'></video>",data,16,true));
    CHECK(page.refresh_video(action) && action.href=="new.mp4" && !action.muted && !action.loop);
    CHECK(page.load_page("<video data-sbl='8'></video>",data,16,true));
    CHECK(!page.refresh_video(action));
    CHECK(page.load_page("<video data-sbl='9' src='other.mp4'></video>",data,16,true));
    CHECK(!page.refresh_video(action));
    CHECK(page.load_page("<video><source type='application/x-mpegURL' src='live.m3u8'></video>",data,16));
    CHECK(!page.focus_next(false));
    CHECK(page.load_page("<video src='movie.mp4' hidden></video>",data,16));
    CHECK(!page.focus_next(false));
}

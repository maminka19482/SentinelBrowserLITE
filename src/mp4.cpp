#include "mp4.h"
#include <cstdint>
#include <array>

namespace sbl {
namespace {
using Bytes = std::string_view;

unsigned word(Bytes b, size_t offset) {
    return static_cast<unsigned char>(b[offset])*256u + static_cast<unsigned char>(b[offset+1]);
}

unsigned integer(Bytes b, size_t offset) {
    return (word(b,offset)<<16) | word(b,offset+2);
}

// Progressive 8-bit 4:2:0 AVC only. Read the SPS geometry before MF sees any bytes.
struct Bits {
    std::array<unsigned char,4096> data{};
    unsigned size=0, pos=0;
    bool valid=true;
    unsigned read(unsigned count) {
        if (count>31 || pos+count>size*8) { valid=false; return 0; }
        unsigned value=0;
        while (count--) {
            value=value*2+((data[pos/8]>>(7-pos%8))&1);
            ++pos;
        }
        return value;
    }
    unsigned ue() {
        unsigned zeros=0;
        while (valid && !read(1)) if (++zeros>20) { valid=false; return 0; }
        return (1u<<zeros)-1+read(zeros);
    }
};

bool geometry(Bytes nal,unsigned width,unsigned height) {
    Bits b;
    if (nal.size()<5 || nal.size()>b.data.size() || (nal[0]&0x9f)!=7) return false;
    unsigned zeros=0;
    for (unsigned char byte:nal.substr(1)) {
        if (zeros==2 && byte==3) { zeros=0; continue; }
        b.data[b.size++]=byte;
        zeros=byte ? 0 : zeros+1;
    }
    const auto profile=b.read(8);
    b.read(8);
    if (b.read(8)>42 || b.ue()>31) return false;
    if (profile==100) {
        if (b.ue()!=1 || b.ue()!=0 || b.ue()!=0 || b.read(1) || b.read(1)) return false;
    } else if (profile!=66 && profile!=77) return false;
    if (b.ue()>12) return false;
    const auto order=b.ue();
    if (order==0) { if (b.ue()>12) return false; }
    else if (order!=2) return false;
    if (b.ue()>16) return false;
    b.read(1);
    const auto cols=b.ue()+1,rows=b.ue()+1;
    if (!b.valid || cols>120 || rows>120 || cols*rows>120*68 || !b.read(1)) return false;
    b.read(1);
    unsigned cropX=0,cropY=0;
    if (b.read(1)) {
        cropX=b.ue(); cropX+=b.ue();
        cropY=b.ue(); cropY+=b.ue();
    }
    b.read(1); // vui_parameters_present_flag
    return b.valid && width+2*cropX==cols*16 && height+2*cropY==rows*16;
}

bool configuration(Bytes avcc,unsigned width,unsigned height) {
    if (avcc.size()<8 || avcc[0]!=1 || (avcc[4]&255)!=255 || (avcc[5]&255)!=0xe1) return false;
    const auto n=word(avcc,6);
    if (n>avcc.size()-8 || !geometry(avcc.substr(8,n),width,height) || avcc.substr(1,3)!=avcc.substr(9,3)) return false;
    if (avcc.substr(8,n).find(Bytes("\0\0\1",3))!=Bytes::npos) return false;
    avcc.remove_prefix(8+n);
    if (avcc.size()<4 || avcc[0]!=1) return false;
    const auto p=word(avcc,1);
    if (p<2 || p>avcc.size()-3 || (avcc[3]&0x9f)!=8) return false;
    if (avcc.substr(3,p).find(Bytes("\0\0\1",3))!=Bytes::npos) return false;
    avcc.remove_prefix(3+p);
    return avcc.empty() || avcc==Bytes("\xfd\xf8\xf8\0",4);
}

// Accept an ordinary self-contained MP4, never a playlist or an external media reference.
// The decoder still validates the compressed streams. Only walk the box types we consume.
struct Movie {
    unsigned boxes = 0, tracks = 0, videos = 0;
    Bytes file, payload, samples;
    struct Box { Bytes type, body; };

    bool next(Bytes& input, Box& box) {
        if (++boxes>4096 || input.size()<8) return false;
        size_t size=integer(input,0), header=8;
        if (!size) size=input.size();
        else if (size==1) {
            if (input.size()<16 || integer(input,8)) return false;
            size=integer(input,12);
            header=16;
        }
        if (size<header || size>input.size()) return false;
        box={input.substr(4,4),input.substr(header,size-header)};
        input.remove_prefix(size);
        return true;
    }

    bool child(Bytes input, Bytes type, Bytes& body) {
        bool found=false;
        Box box;
        while (!input.empty()) {
            if (!next(input,box)) return false;
            if (box.type==type) {
                if (found) return false;
                found=true;
                body=box.body;
            }
        }
        return found;
    }

    bool track(Bytes input) {
        Bytes media, info, data, refs, table, descriptions;
        if (++tracks>4 || !child(input,"mdia",media) || !child(media,"minf",info) ||
            !child(info,"dinf",data) || !child(data,"dref",refs) || refs.size()<8 || integer(refs,4)!=1 ||
            !child(info,"stbl",table) || !child(table,"stsd",descriptions) || descriptions.size()<8 ||
            integer(descriptions,4)!=1) return false;
        refs.remove_prefix(8);
        descriptions.remove_prefix(8);
        Box ref, sample;
        if (!next(refs,ref) || !refs.empty() || ref.type!="url " || ref.body.size()!=4 || integer(ref.body,0)!=1 ||
            !next(descriptions,sample) || !descriptions.empty() || sample.body.size()<28 || word(sample.body,6)!=1) return false;
        Bytes handler;
        if (!child(media,"hdlr",handler) || handler.size()<12) return false;
        if (sample.type=="mp4a") return handler.substr(8,4)=="soun";
        if (sample.type!="avc1" || handler.substr(8,4)!="vide" || sample.body.size()<78) return false;
        Bytes avcc;
        const auto width=word(sample.body,24), height=word(sample.body,26);
        samples=table;
        return ++videos==1 && width && height && width<=1920 && height<=1920 && width*height<=1920*1080 &&
            child(sample.body.substr(78),"avcC",avcc) && configuration(avcc,width,height);
    }

    // Walk actual video samples, not a byte search across interleaved audio. Only
    // ordinary 32-bit chunk offsets, sample sizes and four-byte NAL lengths.
    bool check_samples() {
        Bytes chunks, sizes, runs;
        if (!child(samples,"stco",chunks) || !child(samples,"stsz",sizes) || !child(samples,"stsc",runs)) return false;
        Box box;
        while (!samples.empty()) if (!next(samples,box) || box.type=="co64" || box.type=="stz2") return false;
        if (chunks.size()<12 || sizes.size()<12 || runs.size()<20 || integer(chunks,0) || integer(sizes,0) || integer(runs,0)) return false;
        const size_t count=integer(sizes,8), fixed=integer(sizes,4), num=integer(chunks,4), entries=integer(runs,4);
        if (!count || count>250000 || !num || num>count || !entries || entries>num || chunks.size()!=8+4*num ||
            sizes.size()!=12+(fixed ? 0 : 4*count) || runs.size()!=8+12*entries || integer(runs,8)!=1) return false;
        const size_t start=payload.data()-file.data(), end=start+payload.size();
        size_t sample=0,run=0,last=start;
        for (size_t i=1;i<=num;++i) {
            if (run+1<entries && integer(runs,8+12*(run+1))==i) ++run;
            const auto per=integer(runs,12+12*run);
            size_t offset=integer(chunks,4+4*i);
            if (offset<last || offset>=end || !per || per>count-sample || integer(runs,16+12*run)!=1) return false;
            for (unsigned j=0;j<per;++j,++sample) {
                const size_t n=fixed ? fixed : integer(sizes,12+4*sample);
                if (!n || n>end-offset) return false;
                auto frame=file.substr(offset,n);
                offset+=n;
                bool slice=false;
                while (!frame.empty()) {
                    if (frame.size()<5) return false;
                    const auto length=integer(frame,0);
                    if (!length || length>frame.size()-4 || (frame[4]&0x80)) return false;
                    // No embedded Annex B boundaries after conversion from length-prefixed AVC.
                    if (frame.substr(4,length).find(Bytes("\0\0\1",3))!=Bytes::npos) return false;
                    const auto type=frame[4]&31;
                    if (type==1 || type==5) slice=true;
                    else if (type!=6 && type!=9 && type!=12) return false;
                    frame.remove_prefix(4+length);
                }
                if (!slice) return false;
            }
            last=offset;
        }
        return sample==count && run+1==entries;
    }

    bool parse(Bytes input) {
        file=input;
        Box box;
        if (input.size()>video_limit || !next(input,box) || box.type!="ftyp" || box.body.size()<8) return false;
        bool data=false, movie=false;
        while (!input.empty()) {
            if (!next(input,box)) return false;
            if (box.type=="mdat") {
                if (data || box.body.empty()) return false;
                payload=box.body;
                data=true;
            }
            if (box.type=="moof" || box.type=="ftyp") return false;
            if (box.type!="moov") continue;
            if (movie) return false;
            movie=true;
            auto content=box.body;
            while (!content.empty()) {
                if (!next(content,box) || box.type=="mvex" || box.type=="rmra") return false;
                if (box.type=="trak" && !track(box.body)) return false;
            }
        }
        return movie && data && videos==1 && check_samples();
    }
};
}

bool playable_mp4(std::string_view bytes) { return Movie{}.parse(bytes); }
}

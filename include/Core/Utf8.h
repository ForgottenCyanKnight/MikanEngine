#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

namespace Core {
// Decode text code points, not individual bytes. Invalid sequences consume one
// byte and produce U+FFFD; surrogate/overlong/out-of-range encodings are rejected.
inline std::vector<uint32_t> DecodeUtf8(std::string_view text) {
    std::vector<uint32_t> out;out.reserve(text.size());
    for(size_t i=0;i<text.size();) {
        const auto c=uint8_t(text[i]);
        if(c<0x80) {out.push_back(c);++i;continue;}
        const unsigned length=c>=0xC2 && c<=0xDF?2:c>=0xE0 && c<=0xEF?3:c>=0xF0 && c<=0xF4?4:0;
        uint32_t code=length?c&((1u<<(7-length))-1):0;
        bool valid=length && i+length<=text.size();
        for(unsigned j=1;valid && j<length;++j) {
            const auto next=uint8_t(text[i+j]);valid=(next&0xC0)==0x80;code=(code<<6)|(next&0x3F);
        }
        valid=valid && code>=(length==2?0x80u:length==3?0x800u:0x10000u) && code<=0x10FFFF && !(code>=0xD800 && code<=0xDFFF);
        out.push_back(valid?code:0xFFFD);i+=valid?length:1;
    }
    return out;
}
} // namespace Core

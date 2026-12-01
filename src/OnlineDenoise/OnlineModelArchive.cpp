#include "OnlineModelAssets.h"
#include <zlib.h>
#include <algorithm>
#include <array>
#include <fstream>

namespace Stack::OnlineDenoise {
namespace {
std::uint16_t U16(const unsigned char* data) {
    return std::uint16_t(data[0]) | (std::uint16_t(data[1]) << 8);
}
std::uint32_t U32(const unsigned char* data) {
    return U16(data) | (std::uint32_t(U16(data+2)) << 16);
}
bool InflateMember(std::istream& input, std::ofstream& out, std::uint64_t compressed,
                   std::uint64_t expected, const std::function<bool()>& canceled) {
    z_stream stream{};
    if (inflateInit2(&stream,-MAX_WBITS) != Z_OK) return false;
    struct End { z_stream& s; ~End() { inflateEnd(&s); } } end{stream};
    std::array<Bytef,64*1024> in{}, decoded{};
    std::uint64_t written=0;
    for (;;) {
        if (canceled()) return false;
        if (!stream.avail_in && compressed) {
            const auto count=static_cast<uInt>(std::min<std::uint64_t>(compressed,in.size()));
            if (!input.read(reinterpret_cast<char*>(in.data()),count)) return false;
            stream.next_in=in.data(); stream.avail_in=count;
            compressed-=count;
        }
        stream.next_out=decoded.data(); stream.avail_out=static_cast<uInt>(decoded.size());
        const int status=inflate(&stream,Z_NO_FLUSH);
        const auto count=decoded.size()-stream.avail_out;
        if (count>expected-written || !out.write(reinterpret_cast<char*>(decoded.data()),count)) return false;
        written+=count;
        if (status==Z_STREAM_END) return !compressed && !stream.avail_in && written==expected;
        if (status!=Z_OK || (!count && !stream.avail_in && !compressed)) return false;
    }
}
}

bool ExtractModelMember(const ModelAsset& asset, const std::filesystem::path& archive,
                        const std::filesystem::path& target, const std::function<bool()>& canceled,
                        std::string& error) {
    // Only local-file headers from the already SHA-verified ZIP are needed.
    // The catalog sets the destination. No member name becomes an output path.
    std::ifstream input(archive,std::ios::binary);
    std::array<unsigned char,30> header{};
    while (!canceled() && input.read(reinterpret_cast<char*>(header.data()),header.size())) {
        if (U32(header.data())!=0x04034b50 || U16(header.data()+6)!=0) break;
        const auto len=U16(header.data()+26), extra=U16(header.data()+28);
        if (len>1024) break;
        std::string name(len,'\0');
        if (!input.read(name.data(),len) || !input.seekg(extra,std::ios::cur)) break;
        const auto compressed=U32(header.data()+18);
        if (name != asset.archiveMember) {
            if (!input.seekg(compressed,std::ios::cur)) break;
            continue;
        }
        if (U16(header.data()+8)!=8 || U32(header.data()+22)!=asset.bytes) break;
        std::ofstream out(target,std::ios::binary | std::ios::trunc);
        if (out && InflateMember(input,out,compressed,asset.bytes,canceled)) {
            out.close();
            if (out) return true;
        }
        break;
    }
    error="Could not unpack the expected model from the downloaded package.";
    return false;
}
} // namespace Stack::OnlineDenoise

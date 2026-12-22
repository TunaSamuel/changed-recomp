#include "inflate.h"

#include <cstring>
#include <stdexcept>

namespace rgss {
namespace {

struct Huffman {
    short count[16];
    short symbol[288];
};

struct State {
    const uint8_t *in;
    size_t size;
    size_t pos = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    std::string out;

    int bits(int need) {
        int val = 0;
        for (int i = 0; i < need; ++i) {
            if (bitcnt == 0) {
                if (pos >= size) throw std::runtime_error("deflate: unexpected end of data");
                bitbuf = in[pos++];
                bitcnt = 8;
            }
            val |= static_cast<int>(bitbuf & 1) << i;
            bitbuf >>= 1;
            --bitcnt;
        }
        return val;
    }

    int decode(const Huffman &h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= bits(1);
            int count = h.count[len];
            if (code - first < count) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        throw std::runtime_error("deflate: bad Huffman code");
    }
};

void build(Huffman &h, const short *lengths, int n) {
    std::memset(&h, 0, sizeof h);
    for (int s = 0; s < n; ++s) h.count[lengths[s]]++;
    h.count[0] = 0;
    short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; ++len) offs[len + 1] = offs[len] + h.count[len];
    for (int s = 0; s < n; ++s)
        if (lengths[s]) h.symbol[offs[lengths[s]]++] = static_cast<short>(s);
}

const short LEN_BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                            31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const short LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                             2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const short DIST_BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                             193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
                             4097, 6145, 8193, 12289, 16385, 24577};
const short DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                              6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void codes(State &s, const Huffman &lencode, const Huffman &distcode) {
    for (;;) {
        int sym = s.decode(lencode);
        if (sym < 256) {
            s.out.push_back(static_cast<char>(sym));
        } else if (sym == 256) {
            return;
        } else {
            sym -= 257;
            if (sym >= 29) throw std::runtime_error("deflate: bad length code");
            int len = LEN_BASE[sym] + s.bits(LEN_EXTRA[sym]);
            int dsym = s.decode(distcode);
            if (dsym >= 30) throw std::runtime_error("deflate: bad distance code");
            int dist = DIST_BASE[dsym] + s.bits(DIST_EXTRA[dsym]);
            if (static_cast<size_t>(dist) > s.out.size())
                throw std::runtime_error("deflate: distance too far back");
            size_t from = s.out.size() - dist;
            for (int i = 0; i < len; ++i) s.out.push_back(s.out[from + i]);
        }
    }
}

} // namespace

std::string zlibInflate(const uint8_t *data, size_t size) {
    if (size < 2) throw std::runtime_error("zlib: stream too short");
    int cmf = data[0], flg = data[1];
    if ((cmf & 0x0f) != 8) throw std::runtime_error("zlib: not a deflate stream");
    if ((cmf * 256 + flg) % 31 != 0) throw std::runtime_error("zlib: bad header checksum");
    State s;
    s.in = data + 2;
    s.size = size - 2;
    s.out.reserve(size * 6);

    for (;;) {
        int last = s.bits(1);
        int type = s.bits(2);
        if (type == 0) {                       // stored
            s.bitbuf = 0;
            s.bitcnt = 0;
            if (s.pos + 4 > s.size) throw std::runtime_error("deflate: short stored block");
            unsigned len = s.in[s.pos] | (s.in[s.pos + 1] << 8);
            s.pos += 4;
            if (s.pos + len > s.size) throw std::runtime_error("deflate: short stored data");
            s.out.append(reinterpret_cast<const char *>(s.in + s.pos), len);
            s.pos += len;
        } else if (type == 1) {                // fixed Huffman
            Huffman lencode, distcode;
            short lengths[288];
            int i = 0;
            for (; i < 144; ++i) lengths[i] = 8;
            for (; i < 256; ++i) lengths[i] = 9;
            for (; i < 280; ++i) lengths[i] = 7;
            for (; i < 288; ++i) lengths[i] = 8;
            build(lencode, lengths, 288);
            for (i = 0; i < 30; ++i) lengths[i] = 5;
            build(distcode, lengths, 30);
            codes(s, lencode, distcode);
        } else if (type == 2) {                // dynamic Huffman
            int hlit = s.bits(5) + 257;
            int hdist = s.bits(5) + 1;
            int hclen = s.bits(4) + 4;
            static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                                            11, 4, 12, 3, 13, 2, 14, 1, 15};
            short lengths[320];
            std::memset(lengths, 0, sizeof lengths);
            for (int i = 0; i < hclen; ++i) lengths[order[i]] = static_cast<short>(s.bits(3));
            Huffman lencode, distcode;
            build(lencode, lengths, 19);
            int n = 0;
            while (n < hlit + hdist) {
                int sym = s.decode(lencode);
                if (sym < 16) {
                    lengths[n++] = static_cast<short>(sym);
                } else {
                    int len = 0, rep = 0;
                    if (sym == 16) {
                        if (n == 0) throw std::runtime_error("deflate: repeat with no previous length");
                        len = lengths[n - 1];
                        rep = 3 + s.bits(2);
                    } else if (sym == 17) {
                        rep = 3 + s.bits(3);
                    } else {
                        rep = 11 + s.bits(7);
                    }
                    if (n + rep > hlit + hdist) throw std::runtime_error("deflate: too many lengths");
                    while (rep--) lengths[n++] = static_cast<short>(len);
                }
            }
            build(lencode, lengths, hlit);
            build(distcode, lengths + hlit, hdist);
            codes(s, lencode, distcode);
        } else {
            throw std::runtime_error("deflate: invalid block type");
        }
        if (last) break;
    }
    return s.out;
}

} // namespace rgss

#include "marshal.h"

#include <cerrno>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>

// ---------------------------------------------------------------------------
// Value helpers
// ---------------------------------------------------------------------------
const VPtr *Value::ivar(const std::string &name) const {
    for (auto &kv : ivars)
        if (kv.first == name) return &kv.second;
    return nullptr;
}

static VPtr nilValue() { return std::make_shared<Value>(); }

int ivInt(const VPtr &v, const std::string &n, int def) {
    if (!v) return def;
    const VPtr *p = v->ivar(n);
    if (!p || (*p)->type != Value::INT) return def;
    return static_cast<int>((*p)->i);
}
long long ivLong(const VPtr &v, const std::string &n, long long def) {
    if (!v) return def;
    const VPtr *p = v->ivar(n);
    if (!p || (*p)->type != Value::INT) return def;
    return (*p)->i;
}
double ivFloat(const VPtr &v, const std::string &n, double def) {
    if (!v) return def;
    const VPtr *p = v->ivar(n);
    if (!p) return def;
    if ((*p)->type == Value::FLOAT) return (*p)->f;
    if ((*p)->type == Value::INT) return static_cast<double>((*p)->i);
    return def;
}
bool ivBool(const VPtr &v, const std::string &n, bool def) {
    if (!v) return def;
    const VPtr *p = v->ivar(n);
    if (!p || (*p)->type != Value::BOOL) return def;
    return (*p)->b;
}
std::string ivStr(const VPtr &v, const std::string &n, const std::string &def) {
    if (!v) return def;
    const VPtr *p = v->ivar(n);
    if (!p || (*p)->type != Value::STR) return def;
    return (*p)->s;
}
VPtr ivGet(const VPtr &v, const std::string &n) {
    if (!v) return nullptr;
    const VPtr *p = v->ivar(n);
    return p ? *p : nullptr;
}
std::vector<VPtr> ivArr(const VPtr &v, const std::string &n) {
    VPtr a = ivGet(v, n);
    if (!a || a->type != Value::ARRAY) return {};
    return a->items;
}
std::vector<int> ivIntArr(const VPtr &v, const std::string &n) {
    std::vector<int> out;
    for (auto &e : ivArr(v, n))
        if (e && e->type == Value::INT) out.push_back(static_cast<int>(e->i));
    return out;
}
std::vector<std::string> ivStrArr(const VPtr &v, const std::string &n) {
    std::vector<std::string> out;
    for (auto &e : ivArr(v, n))
        if (e && e->type == Value::STR) out.push_back(e->s);
    return out;
}

// ---------------------------------------------------------------------------
// Marshal reader
// ---------------------------------------------------------------------------
namespace {

class Reader {
public:
    explicit Reader(const std::vector<uint8_t> &d) : d_(d) {}

    VPtr read() {
        if (d_.size() < 2) throw std::runtime_error("file too short");
        uint8_t major = u8(), minor = u8();
        if (major != 4) throw std::runtime_error("unsupported Marshal version " + std::to_string(major));
        (void)minor;
        links_.clear();
        symbols_.clear();
        stack_.clear();
        return parse();
    }
    bool more() const { return pos_ < d_.size(); }

private:
    const std::vector<uint8_t> &d_;
    size_t pos_ = 0;
    std::vector<VPtr> links_;
    std::vector<std::string> symbols_;

    [[noreturn]] void fail(const std::string &m) {
        std::string trace;
        for (auto &s : stack_) trace += "\n  in " + s;
        throw std::runtime_error(m + " at offset " + std::to_string(pos_) + trace);
    }
    std::vector<std::string> stack_;
    uint8_t u8() {
        if (pos_ >= d_.size()) fail("truncated stream");
        return d_[pos_++];
    }
    int32_t i32() {
        if (pos_ + 4 > d_.size()) fail("truncated int32");
        uint32_t v = uint32_t(d_[pos_]) | (uint32_t(d_[pos_ + 1]) << 8) |
                     (uint32_t(d_[pos_ + 2]) << 16) | (uint32_t(d_[pos_ + 3]) << 24);
        pos_ += 4;
        return static_cast<int32_t>(v);
    }
    int64_t fixnum() {
        uint8_t c = u8();
        if (c == 0) return 0;
        if (c >= 5 && c < 128) return int64_t(c) - 5;          // short positive
        if (c >= 128 && c < 252) return int64_t(static_cast<int8_t>(c)) + 5;  // short negative
        // Long form: 1..4 bytes, least significant first.
        // 0x01..0x04 = positive, 0xfc..0xff = negative of the same width.
        bool neg = c >= 252;
        int n = neg ? 256 - int(c) : int(c);
        int64_t v = 0;
        for (int k = 0; k < n; ++k) v |= int64_t(u8()) << (8 * k);
        if (neg) {
            int shift = 64 - 8 * n;
            v = (v << shift) >> shift;
        }
        return v;
    }
    std::string bytes(size_t n) {
        if (n > d_.size() - std::min(pos_, d_.size())) fail("string length out of range");
        if (pos_ + n > d_.size()) fail("truncated string");
        std::string s(reinterpret_cast<const char *>(d_.data() + pos_), n);
        pos_ += n;
        return s;
    }
    void skip(size_t n) {
        if (n > d_.size() - std::min(pos_, d_.size())) fail("blob length out of range");
        pos_ += n;
    }
    std::string symbol() {
        if (u8() != ':') fail("expected symbol");
        size_t n = static_cast<size_t>(fixnum());
        std::string s = bytes(n);
        symbols_.push_back(s);
        return s;
    }
    std::string symRef() {
        if (u8() != ';') fail("expected symlink");
        int64_t idx = fixnum();
        if (idx < 0 || idx >= int64_t(symbols_.size())) fail("bad symlink");
        return symbols_[static_cast<size_t>(idx)];
    }
    std::string anySymbol() {
        uint8_t c = d_[pos_];
        if (c == ':') return symbol();
        if (c == ';') return symRef();
        fail("expected symbol");
    }
    VPtr link() {
        if (u8() != '@') fail("expected link");
        int64_t idx = fixnum();
        if (idx < 0 || idx >= int64_t(links_.size())) fail("bad object link");
        return links_[static_cast<size_t>(idx)];
    }

    void attachIvars(const VPtr &v) {
        int64_t n = fixnum();
        if (n < 0) fail("bad ivar count");
        for (int64_t k = 0; k < n; ++k) {
            std::string name = anySymbol();
            v->ivars.emplace_back(name, parse());
        }
    }

    VPtr parse() {
        if (stack_.size() > 4096) fail("nesting too deep");
        size_t start = pos_;
        uint8_t c = u8();
        struct Frame {
            std::vector<std::string> &s;
            ~Frame() { s.pop_back(); }
        };
        stack_.push_back("type '" + std::string(1, char(c)) + "' at " + std::to_string(start));
        Frame frame{stack_};
        switch (c) {
        case '0': return nilValue();
        case 'T': { auto v = std::make_shared<Value>(); v->type = Value::BOOL; v->b = true; return v; }
        case 'F': { auto v = std::make_shared<Value>(); v->type = Value::BOOL; v->b = false; return v; }
        case 'i': { auto v = std::make_shared<Value>(); v->type = Value::INT; v->i = fixnum(); return v; }
        case 'l': {
            int8_t sign = static_cast<int8_t>(u8());
            int64_t n = fixnum();                 // number of 16-bit words
            uint64_t acc = 0;
            for (int64_t k = 0; k < n; ++k) {
                uint16_t w = uint16_t(u8()) | (uint16_t(u8()) << 8);
                if (k < 4) acc |= uint64_t(w) << (16 * k);
            }
            auto v = std::make_shared<Value>();
            v->type = Value::BIGNUM;
            v->i = sign < 0 ? -static_cast<long long>(acc) : static_cast<long long>(acc);
            links_.push_back(v);
            return v;
        }
        case 'f': {
            std::string s = bytes(static_cast<size_t>(fixnum()));
            auto v = std::make_shared<Value>();
            v->type = Value::FLOAT;
            if (s == "inf") v->f = HUGE_VAL;
            else if (s == "-inf") v->f = -HUGE_VAL;
            else if (s == "nan") v->f = 0.0 / 0.0;
            else v->f = std::strtod(s.c_str(), nullptr);
            links_.push_back(v);
            return v;
        }
        case '"': {
            size_t n = static_cast<size_t>(fixnum());
            auto v = std::make_shared<Value>();
            v->type = Value::STR;
            v->s = bytes(n);
            links_.push_back(v);
            return v;
        }
        case ':': {
            auto v = std::make_shared<Value>();
            v->type = Value::SYM;
            --pos_;
            v->s = symbol();
            return v;
        }
        case ';': {
            auto v = std::make_shared<Value>();
            v->type = Value::SYM;
            --pos_;
            v->s = symRef();
            return v;
        }
        case '@': {
            --pos_;
            return link();
        }
        case '[': {
            int64_t n = fixnum();
            auto v = std::make_shared<Value>();
            v->type = Value::ARRAY;
            links_.push_back(v);
            v->items.reserve(static_cast<size_t>(n < 0 ? 0 : n));
            for (int64_t k = 0; k < n; ++k) v->items.push_back(parse());
            return v;
        }
        case '{': {
            int64_t n = fixnum();
            auto v = std::make_shared<Value>();
            v->type = Value::HASH;
            links_.push_back(v);
            for (int64_t k = 0; k < n; ++k) {
                VPtr key = parse();
                VPtr val = parse();
                v->pairs.emplace_back(key, val);
            }
            return v;
        }
        case 'o': {
            std::string cls = anySymbol();
            auto v = std::make_shared<Value>();
            v->type = Value::OBJECT;
            v->s = cls;
            links_.push_back(v);
            attachIvars(v);
            return v;
        }
        case 'S': {
            // Ruby Struct: class name, member count, member values (no names).
            std::string cls = anySymbol();
            auto v = std::make_shared<Value>();
            v->type = Value::STRUCT;
            v->s = cls;
            links_.push_back(v);
            int64_t n = fixnum();
            if (n < 0 || n > 64) fail("bad struct member count");
            static const char *moveCommand[] = {"code", "parameters"};
            for (int64_t k = 0; k < n; ++k) {
                std::string name;
                if (cls == "RPG::MoveCommand" && k < 2) name = moveCommand[k];
                else name = "m" + std::to_string(k);
                v->ivars.emplace_back(name, parse());
            }
            return v;
        }
        case 'u': {
            std::string cls = anySymbol();
            size_t n = static_cast<size_t>(fixnum());
            if (n > d_.size() - std::min(pos_, d_.size())) fail("userdata length out of range");
            auto v = std::make_shared<Value>();
            v->type = Value::USERDEF;
            v->s = cls;
            links_.push_back(v);
            v->bytes.assign(d_.begin() + static_cast<long>(pos_),
                            d_.begin() + static_cast<long>(pos_ + n));
            pos_ += n;
            return v;        }
        case 'U': {
            // Ruby UserMarshal: class name, then one normal Marshal value
            // (the result of marshal_dump). RGSS uses this for Font.
            std::string cls = anySymbol();
            auto v = std::make_shared<Value>();
            v->type = Value::USERMARSHAL;
            v->s = cls;
            links_.push_back(v);
            v->items.push_back(parse());
            return v;
        }
        case 'C': {
            std::string cls = anySymbol();
            auto v = std::make_shared<Value>();
            v->type = Value::CLASSREF;
            v->s = cls;
            links_.push_back(v);
            return v;
        }
        case 'c':
        case 'm':
        case 'M': {
            std::string name = bytes(static_cast<size_t>(fixnum()));
            auto v = std::make_shared<Value>();
            v->type = Value::CLASSREF;
            v->s = name;
            links_.push_back(v);
            return v;
        }
        case 'e': {
            bytes(static_cast<size_t>(fixnum()));   // extended module name
            return parse();
        }
        case 'I': {
            VPtr v = parse();
            attachIvars(v);
            return v;
        }
        default:
            fail(std::string("unknown Marshal type '") + char(c) + "'");
        }
    }
};

// --- binary readers used for the RGSS user-defined classes -----------------
struct Bin {
    const std::vector<uint8_t> &d;
    size_t p = 0;
    int32_t i32() {
        if (p + 4 > d.size()) throw std::runtime_error("short userdef");
        uint32_t v = uint32_t(d[p]) | (uint32_t(d[p + 1]) << 8) |
                     (uint32_t(d[p + 2]) << 16) | (uint32_t(d[p + 3]) << 24);
        p += 4;
        return static_cast<int32_t>(v);
    }
    double f64() {
        if (p + 8 > d.size()) throw std::runtime_error("short userdef");
        double v;
        std::memcpy(&v, d.data() + p, 8);
        p += 8;
        return v;
    }
    int16_t i16() {
        if (p + 2 > d.size()) throw std::runtime_error("short userdef");
        int16_t v;
        std::memcpy(&v, d.data() + p, 2);
        p += 2;
        return v;
    }
};

} // namespace

VPtr marshalParse(const std::vector<uint8_t> &data) {
    Reader r(data);
    return r.read();
}

VPtr marshalLoadFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    if (data.empty()) throw std::runtime_error("empty file " + path);
    return marshalParse(data);
}

std::vector<VPtr> marshalParseMany(const std::vector<uint8_t> &data) {
    Reader r(data);
    std::vector<VPtr> out;
    while (r.more()) out.push_back(r.read());
    if (out.empty()) throw std::runtime_error("empty Marshal stream");
    return out;
}

std::vector<VPtr> marshalLoadFileMany(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    if (data.empty()) throw std::runtime_error("empty file " + path);
    return marshalParseMany(data);
}

// ---------------------------------------------------------------------------
// JSON writer
// ---------------------------------------------------------------------------
namespace {

void escape(std::string &out, const std::string &s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += char(c);
            }
        }
    }
    out += '"';
}

void pad(std::string &out, int n) { out.append(static_cast<size_t>(n), ' '); }

void tableJson(std::string &out, const std::vector<uint8_t> &b, int indent) {
    Bin in{b, 0};
    int32_t dim = in.i32();
    int32_t xs = in.i32(), ys = in.i32(), zs = in.i32();
    if (dim < 0 || dim > 3 || xs < 0 || ys < 0 || zs < 0) {
        out += "\"<corrupt table>\"";
        return;
    }
    long long count = 1LL * (dim >= 2 ? xs : 1) * (dim == 3 ? ys : 1) * (dim == 3 ? zs : 1);
    if (dim == 2) count = 1LL * xs * ys;
    if (dim == 1) count = xs;
    in.i32();   // element count, written before the data
    out += "{\"__table\":{\"dim\":";
    out += std::to_string(dim);
    out += ",\"xsize\":" + std::to_string(xs) + ",\"ysize\":" + std::to_string(ys) +
           ",\"zsize\":" + std::to_string(zs) + ",\"data\":[";
    for (long long k = 0; k < count; ++k) {
        if (in.p + 2 > b.size()) break;
        if (k) out += ',';
        out += std::to_string(in.i16());
    }
    out += "]}}";
    (void)indent;
}

void write(std::string &out, const VPtr &v, int indent) {
    if (!v) { out += "null"; return; }
    switch (v->type) {
    case Value::NIL: out += "null"; break;
    case Value::BOOL: out += v->b ? "true" : "false"; break;
    case Value::INT:
    case Value::BIGNUM: out += std::to_string(v->i); break;
    case Value::FLOAT: {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.17g", v->f);
        out += buf;
        break;
    }
    case Value::STR: escape(out, v->s); break;
    case Value::SYM: out += "{\"__sym\":"; escape(out, v->s); out += '}'; break;
    case Value::CLASSREF: out += "{\"__classref\":"; escape(out, v->s); out += '}'; break;
    case Value::ARRAY: {
        out += '[';
        bool first = true;
        for (auto &e : v->items) {
            if (!first) out += ',';
            first = false;
            write(out, e, indent + 2);
        }
        out += ']';
        break;
    }
    case Value::HASH: {
        out += '{';
        bool first = true;
        for (auto &kv : v->pairs) {
            if (!first) out += ',';
            first = false;
            // keys are nearly always integers in RPG Maker data
            if (kv.first && kv.first->type == Value::INT) {
                out += '"' + std::to_string(kv.first->i) + "\":";
            } else if (kv.first && kv.first->type == Value::SYM) {
                escape(out, kv.first->s);
                out += ':';
            } else {
                std::string k;
                write(k, kv.first, indent + 2);
                escape(out, k);
                out += ':';
            }
            write(out, kv.second, indent + 2);
        }
        out += '}';
        break;
    }
    case Value::OBJECT:
    case Value::STRUCT: {
        out += "{\"__class\":";
        escape(out, v->s);
        for (auto &kv : v->ivars) {
            out += ',';
            escape(out, kv.first);
            out += ':';
            write(out, kv.second, indent + 2);
        }
        out += '}';
        break;
    }
    case Value::USERDEF:
    case Value::USERMARSHAL: {
        if (v->s == "Table") {
            tableJson(out, v->bytes, indent);
        } else if (v->s == "Color" || v->s == "Tone") {
            Bin in{v->bytes, 0};
            out += "{\"__" + v->s + "\":[";
            for (int k = 0; k < 4; ++k) {
                if (k) out += ',';
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.17g", in.f64());
                out += buf;
            }
            out += "]}";
        } else {
            out += "{\"__userdef\":";
            escape(out, v->s);
            out += ",\"bytes\":\"";
            static const char hex[] = "0123456789abcdef";
            for (uint8_t c : v->bytes) { out += hex[c >> 4]; out += hex[c & 15]; }
            out += "\"}";
        }
        break;
    }
    }
    (void)pad;
}

} // namespace

std::string toJson(const VPtr &v, int indent) {
    std::string out;
    write(out, v, indent);
    return out;
}

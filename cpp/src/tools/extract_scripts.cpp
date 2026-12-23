// extract_scripts: recover the RGSS Ruby sources from Scripts.rvdata.
//
// usage: extract_scripts <Scripts.rvdata> <output-dir>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

#include "rgss/inflate.h"
#include "rgss/marshal.h"

static void makeDirs(const std::string &path) {
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur += path[i];
        if (path[i] == '/' || i + 1 == path.size()) {
            if (cur.size() > 1 && cur.back() == '/') cur.pop_back();
            if (!cur.empty() && cur != ".") {
#if defined(_WIN32)
                _mkdir(cur.c_str());
#else
                ::mkdir(cur.c_str(), 0755);
#endif
            }
            if (!cur.empty() && i + 1 < path.size()) cur += '/';
        }
    }
}

static std::string sanitize(const std::string &name) {
    std::string out;
    for (unsigned char c : name) {
        if (c < 0x20 || std::strchr("/\\:*?\"<>|", c)) out += '_';
        else out += static_cast<char>(c);
    }
    if (out.size() > 60) out.resize(60);
    if (out.empty()) out = "script";
    return out;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <Scripts.rvdata> <output-dir>\n", argv[0]);
        return 2;
    }
    try {
        VPtr root = marshalLoadFile(argv[1]);
        if (!root || root->type != Value::ARRAY) {
            std::fprintf(stderr, "error: Scripts.rvdata is not a script array\n");
            return 1;
        }
        makeDirs(argv[2]);
        std::string indexPath = std::string(argv[2]) + "/index.txt";
        FILE *index = std::fopen(indexPath.c_str(), "w");
        if (!index) {
            std::fprintf(stderr, "error: cannot write %s: %s\n", indexPath.c_str(), std::strerror(errno));
            return 1;
        }
        int written = 0;
        for (const VPtr &entry : root->items) {
            if (!entry || entry->type != Value::ARRAY || entry->items.size() < 3) continue;
            int id = entry->items[0] && entry->items[0]->type == Value::INT
                         ? static_cast<int>(entry->items[0]->i) : 0;
            std::string name = entry->items[1] && entry->items[1]->type == Value::STR
                                   ? entry->items[1]->s : "";
            const VPtr &blob = entry->items[2];
            if (!blob || blob->type != Value::STR) continue;
            std::string source;
            if (blob->s.size() >= 3 && static_cast<unsigned char>(blob->s[0]) == 0x78) {
                source = rgss::zlibInflate(reinterpret_cast<const uint8_t *>(blob->s.data()),
                                           blob->s.size());
            } else {
                source = blob->s;   // already plain text
            }
            char filename[128];
            std::snprintf(filename, sizeof filename, "%03d_%s.rb", id, sanitize(name).c_str());
            std::string path = std::string(argv[2]) + "/" + filename;
            FILE *f = std::fopen(path.c_str(), "wb");
            if (!f) {
                std::fprintf(stderr, "error: cannot write %s: %s\n", path.c_str(), std::strerror(errno));
                std::fclose(index);
                return 1;
            }
            std::fwrite(source.data(), 1, source.size(), f);
            std::fclose(f);
            std::fprintf(index, "%d\t%s\t%s\n", id, name.c_str(), filename);
            ++written;
        }
        std::fclose(index);
        std::printf("wrote %d scripts to %s\n", written, argv[2]);
        return written > 0 ? 0 : 1;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}

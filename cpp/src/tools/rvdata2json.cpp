// rvdata2json: decode any RPG Maker VX (.rvdata) file to JSON.
#include <cstdio>
#include <string>
#include "rgss/marshal.h"

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <file.rvdata>\n", argv[0]);
        return 2;
    }
    try {
        VPtr root = marshalLoadFile(argv[1]);
        std::string json = toJson(root);
        std::fwrite(json.data(), 1, json.size(), stdout);
        std::fputc('\n', stdout);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}

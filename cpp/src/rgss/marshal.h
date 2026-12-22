// RGSS / Ruby Marshal reader (RPG Maker VX data files).
// Portable C++17, no external dependencies.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct Value;
using VPtr = std::shared_ptr<Value>;

// A generic Ruby object graph. RPG Maker .rvdata files are Ruby Marshal
// streams, so every file decodes to this tree.
struct Value {
    enum Type {
        NIL, BOOL, INT, FLOAT, STR, SYM, ARRAY, HASH,
        OBJECT, STRUCT, USERDEF, USERMARSHAL, CLASSREF, BIGNUM
    };
    Type type = NIL;
    bool b = false;
    long long i = 0;
    double f = 0;
    std::string s;              // string / symbol / class name / user class name
    std::vector<VPtr> items;    // array elements
    std::vector<std::pair<VPtr, VPtr>> pairs;   // hash entries
    std::vector<std::pair<std::string, VPtr>> ivars;  // instance variables
    std::vector<uint8_t> bytes; // USERDEF payload

    bool nil() const { return type == NIL; }
    bool isObj() const { return type == OBJECT || type == STRUCT; }

    const VPtr *ivar(const std::string &name) const;
    bool has(const std::string &name) const { return ivar(name) != nullptr; }
};

// Helpers that read a field of an object and fall back to a default.
int         ivInt(const VPtr &v, const std::string &name, int def = 0);
long long   ivLong(const VPtr &v, const std::string &name, long long def = 0);
double      ivFloat(const VPtr &v, const std::string &name, double def = 0.0);
bool        ivBool(const VPtr &v, const std::string &name, bool def = false);
std::string ivStr(const VPtr &v, const std::string &name, const std::string &def = "");
VPtr        ivGet(const VPtr &v, const std::string &name);
std::vector<VPtr> ivArr(const VPtr &v, const std::string &name);
std::vector<int>  ivIntArr(const VPtr &v, const std::string &name);
std::vector<std::string> ivStrArr(const VPtr &v, const std::string &name);

// Reads one Marshal stream from a file. Throws std::runtime_error on bad data.
VPtr marshalLoadFile(const std::string &path);
VPtr marshalParse(const std::vector<uint8_t> &data);
// Reads all Marshal streams in a file one after another (original save files
// call Marshal.dump many times on the same file).
std::vector<VPtr> marshalLoadFileMany(const std::string &path);
std::vector<VPtr> marshalParseMany(const std::vector<uint8_t> &data);

// Writes the value tree as JSON. Tables, Colors and Tones are decoded too.
std::string toJson(const VPtr &v, int indent = 0);

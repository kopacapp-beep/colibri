// json.h - a small JSON reader for the launcher's machine-readable output.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace kopac {
namespace json {

struct Value {
    enum Type { Null, Boolean, Number, String, Array, Object } type = Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    bool Has(const char* key) const;
    const Value* Get(const char* key) const;
    std::string Str(const char* key, const std::string& fallback = "") const;
    double Num(const char* key, double fallback = 0) const;
    bool Bool(const char* key, bool fallback = false) const;
};

bool Parse(const std::string& input, Value& out);

}  // namespace json
}  // namespace kopac

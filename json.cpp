// json.cpp - the small JSON reader used for the launcher's --json reports.
#include "json.h"

#include <cstdlib>

namespace kopac {
namespace json {
namespace {

struct Reader {
    const std::string& s;
    size_t i = 0;

    void Space() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
    }

    bool Lit(const char* word) {
        size_t n = 0;
        while (word[n]) n++;
        if (s.compare(i, n, word) != 0) return false;
        i += n;
        return true;
    }

    bool String(std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        i++;
        while (i < s.size()) {
            char ch = s[i++];
            if (ch == '"') return true;
            if (ch == '\\') {
                if (i >= s.size()) return false;
                char esc = s[i++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (i + 4 > s.size()) return false;
                        unsigned code = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                        i += 4;
                        if (code < 0x80) {
                            out.push_back((char)code);
                        } else if (code < 0x800) {
                            out.push_back((char)(0xC0 | (code >> 6)));
                            out.push_back((char)(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (code >> 12)));
                            out.push_back((char)(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(ch);
            }
        }
        return false;
    }

    bool Number(double& out) {
        size_t start = i;
        if (i < s.size() && s[i] == '-') i++;
        while (i < s.size() && (isdigit((unsigned char)s[i]) || s[i] == '.')) i++;
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            i++;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
            while (i < s.size() && isdigit((unsigned char)s[i])) i++;
        }
        if (start == i) return false;
        std::string token = s.substr(start, i - start);
        char* end = nullptr;
        out = strtod(token.c_str(), &end);
        return end && *end == '\0';   // "1.2.3" and "12abc" are not numbers
    }

    bool Read(Value& out) {
        Space();
        if (i >= s.size()) return false;
        char ch = s[i];
        if (ch == '{') {
            i++;
            out.type = Value::Object;
            Space();
            if (i < s.size() && s[i] == '}') {
                i++;
                return true;
            }
            while (i < s.size()) {
                Space();
                std::string key;
                if (!String(key)) return false;
                Space();
                if (i >= s.size() || s[i] != ':') return false;
                i++;
                Value v;
                if (!Read(v)) return false;
                out.object.emplace_back(key, std::move(v));
                Space();
                if (i < s.size() && s[i] == ',') {
                    i++;
                    continue;
                }
                if (i < s.size() && s[i] == '}') {
                    i++;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (ch == '[') {
            i++;
            out.type = Value::Array;
            Space();
            if (i < s.size() && s[i] == ']') {
                i++;
                return true;
            }
            while (i < s.size()) {
                Value v;
                if (!Read(v)) return false;
                out.array.push_back(std::move(v));
                Space();
                if (i < s.size() && s[i] == ',') {
                    i++;
                    continue;
                }
                if (i < s.size() && s[i] == ']') {
                    i++;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (ch == '"') {
            out.type = Value::String;
            return String(out.text);
        }
        if (Lit("true")) {
            out.type = Value::Boolean;
            out.boolean = true;
            return true;
        }
        if (Lit("false")) {
            out.type = Value::Boolean;
            out.boolean = false;
            return true;
        }
        if (Lit("null")) {
            out.type = Value::Null;
            return true;
        }
        out.type = Value::Number;
        return Number(out.number);
    }
};

}  // namespace

bool Value::Has(const char* key) const { return Get(key) != nullptr; }

const Value* Value::Get(const char* key) const {
    if (type != Object) return nullptr;
    for (const auto& [k, v] : object)
        if (k == key) return &v;
    return nullptr;
}

std::string Value::Str(const char* key, const std::string& fallback) const {
    const Value* v = Get(key);
    if (!v || v->type != String) return fallback;
    return v->text;
}

double Value::Num(const char* key, double fallback) const {
    const Value* v = Get(key);
    if (!v || v->type != Number) return fallback;
    return v->number;
}

bool Value::Bool(const char* key, bool fallback) const {
    const Value* v = Get(key);
    if (!v || v->type != Boolean) return fallback;
    return v->boolean;
}

bool Parse(const std::string& input, Value& out) {
    Reader r{input};
    if (!r.Read(out)) return false;
    r.Space();
    return r.i >= input.size();   // trailing garbage means the report was not JSON
}

}  // namespace json
}  // namespace kopac

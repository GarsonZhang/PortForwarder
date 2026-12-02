#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mini_json {

enum class Type {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object,
};

class Value {
public:
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    const Value* Find(const std::string& key) const;
    bool IsInteger() const;
    bool AsInt(int& value) const;
};

// 解析严格的 JSON 文本；失败时 error 中带位置说明。
bool Parse(const std::string& text, Value& value, std::string& error);

// 将 UTF-8 字符串转成带引号的 JSON 字符串。
std::string Quote(const std::string& text);

} // namespace mini_json

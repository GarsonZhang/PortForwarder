#include "json.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace mini_json {
namespace {

class Parser {
public:
    explicit Parser(const std::string& text) : text_(text) {}

    bool ParseDocument(Value& value, std::string& error)
    {
        SkipWhitespace();
        if (!ParseValue(value)) {
            error = error_;
            return false;
        }
        SkipWhitespace();
        if (position_ != text_.size()) {
            Fail("JSON 末尾存在多余内容");
            error = error_;
            return false;
        }
        return true;
    }

private:
    bool Fail(const std::string& message)
    {
        if (error_.empty()) {
            error_ = "位置 " + std::to_string(position_ + 1) + "：" + message;
        }
        return false;
    }

    void SkipWhitespace()
    {
        while (position_ < text_.size()) {
            const char ch = text_[position_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                ++position_;
            } else {
                break;
            }
        }
    }

    bool ParseValue(Value& value)
    {
        SkipWhitespace();
        if (position_ >= text_.size()) {
            return Fail("缺少 JSON 值");
        }

        const char ch = text_[position_];
        switch (ch) {
        case '{':
            return ParseObject(value);
        case '[':
            return ParseArray(value);
        case '"':
            value.type = Type::String;
            return ParseString(value.string);
        case 't':
            value.type = Type::Bool;
            value.boolean = true;
            return ParseLiteral("true");
        case 'f':
            value.type = Type::Bool;
            value.boolean = false;
            return ParseLiteral("false");
        case 'n':
            value.type = Type::Null;
            return ParseLiteral("null");
        default:
            if (ch == '-' || (ch >= '0' && ch <= '9')) {
                value.type = Type::Number;
                return ParseNumber(value.number);
            }
            return Fail("无法识别的 JSON 值");
        }
    }

    bool ParseLiteral(const char* literal)
    {
        const size_t length = std::char_traits<char>::length(literal);
        if (text_.compare(position_, length, literal) != 0) {
            return Fail("JSON 字面量无效");
        }
        position_ += length;
        return true;
    }

    bool ParseNumber(double& number)
    {
        const size_t start = position_;
        if (position_ < text_.size() && text_[position_] == '-') {
            ++position_;
        }

        if (position_ >= text_.size() || text_[position_] < '0' || text_[position_] > '9') {
            return Fail("数字格式无效");
        }
        if (text_[position_] == '0') {
            ++position_;
        } else {
            while (position_ < text_.size() && text_[position_] >= '0' && text_[position_] <= '9') {
                ++position_;
            }
        }

        if (position_ < text_.size() && text_[position_] == '.') {
            ++position_;
            if (position_ >= text_.size() || text_[position_] < '0' || text_[position_] > '9') {
                return Fail("小数部分无效");
            }
            while (position_ < text_.size() && text_[position_] >= '0' && text_[position_] <= '9') {
                ++position_;
            }
        }

        if (position_ < text_.size() && (text_[position_] == 'e' || text_[position_] == 'E')) {
            ++position_;
            if (position_ < text_.size() && (text_[position_] == '+' || text_[position_] == '-')) {
                ++position_;
            }
            if (position_ >= text_.size() || text_[position_] < '0' || text_[position_] > '9') {
                return Fail("指数部分无效");
            }
            while (position_ < text_.size() && text_[position_] >= '0' && text_[position_] <= '9') {
                ++position_;
            }
        }

        const std::string token = text_.substr(start, position_ - start);
        char* end = nullptr;
        number = std::strtod(token.c_str(), &end);
        if (end == token.c_str() || *end != '\0') {
            return Fail("数字格式无效");
        }
        return true;
    }

    bool ParseString(std::string& output)
    {
        if (position_ >= text_.size() || text_[position_] != '"') {
            return Fail("缺少字符串引号");
        }
        ++position_;
        output.clear();

        while (position_ < text_.size()) {
            const unsigned char ch = static_cast<unsigned char>(text_[position_++]);
            if (ch == '"') {
                return true;
            }
            if (ch < 0x20) {
                return Fail("字符串中包含未转义的控制字符");
            }
            if (ch != '\\') {
                output.push_back(static_cast<char>(ch));
                continue;
            }

            if (position_ >= text_.size()) {
                return Fail("字符串转义不完整");
            }
            const char escape = text_[position_++];
            switch (escape) {
            case '"':
                output.push_back('"');
                break;
            case '\\':
                output.push_back('\\');
                break;
            case '/':
                output.push_back('/');
                break;
            case 'b':
                output.push_back('\b');
                break;
            case 'f':
                output.push_back('\f');
                break;
            case 'n':
                output.push_back('\n');
                break;
            case 'r':
                output.push_back('\r');
                break;
            case 't':
                output.push_back('\t');
                break;
            case 'u': {
                uint32_t codePoint = 0;
                if (!ReadHex4(codePoint)) {
                    return false;
                }
                if (codePoint >= 0xD800 && codePoint <= 0xDBFF) {
                    if (position_ + 1 >= text_.size() || text_[position_] != '\\' ||
                        text_[position_ + 1] != 'u') {
                        return Fail("Unicode 高代理项缺少低代理项");
                    }
                    position_ += 2;
                    uint32_t low = 0;
                    if (!ReadHex4(low)) {
                        return false;
                    }
                    if (low < 0xDC00 || low > 0xDFFF) {
                        return Fail("Unicode 低代理项无效");
                    }
                    codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
                } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
                    return Fail("Unicode 低代理项缺少高代理项");
                }
                AppendUtf8(codePoint, output);
                break;
            }
            default:
                return Fail("字符串转义字符无效");
            }
        }
        return Fail("字符串没有结束引号");
    }

    bool ReadHex4(uint32_t& value)
    {
        if (position_ + 4 > text_.size()) {
            return Fail("Unicode 转义不完整");
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const char ch = text_[position_++];
            value <<= 4;
            if (ch >= '0' && ch <= '9') {
                value |= static_cast<uint32_t>(ch - '0');
            } else if (ch >= 'a' && ch <= 'f') {
                value |= static_cast<uint32_t>(ch - 'a' + 10);
            } else if (ch >= 'A' && ch <= 'F') {
                value |= static_cast<uint32_t>(ch - 'A' + 10);
            } else {
                return Fail("Unicode 转义包含非十六进制字符");
            }
        }
        return true;
    }

    static void AppendUtf8(uint32_t codePoint, std::string& output)
    {
        if (codePoint <= 0x7F) {
            output.push_back(static_cast<char>(codePoint));
        } else if (codePoint <= 0x7FF) {
            output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
            output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else if (codePoint <= 0xFFFF) {
            output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
            output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else {
            output.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
            output.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
            output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
    }

    bool ParseArray(Value& value)
    {
        if (++depth_ > 64) {
            return Fail("JSON 嵌套层级过深");
        }
        value.type = Type::Array;
        ++position_; // [
        SkipWhitespace();
        if (position_ < text_.size() && text_[position_] == ']') {
            ++position_;
            --depth_;
            return true;
        }

        for (;;) {
            Value item;
            if (!ParseValue(item)) {
                return false;
            }
            value.array.push_back(std::move(item));
            SkipWhitespace();
            if (position_ >= text_.size()) {
                return Fail("数组没有结束方括号");
            }
            if (text_[position_] == ',') {
                ++position_;
                SkipWhitespace();
                continue;
            }
            if (text_[position_] == ']') {
                ++position_;
                --depth_;
                return true;
            }
            return Fail("数组元素之间缺少逗号");
        }
    }

    bool ParseObject(Value& value)
    {
        if (++depth_ > 64) {
            return Fail("JSON 嵌套层级过深");
        }
        value.type = Type::Object;
        ++position_; // {
        SkipWhitespace();
        if (position_ < text_.size() && text_[position_] == '}') {
            ++position_;
            --depth_;
            return true;
        }

        for (;;) {
            SkipWhitespace();
            if (position_ >= text_.size() || text_[position_] != '"') {
                return Fail("对象字段名必须是字符串");
            }
            std::string key;
            if (!ParseString(key)) {
                return false;
            }
            for (const auto& entry : value.object) {
                if (entry.first == key) {
                    return Fail("对象中存在重复字段 \"" + key + "\"");
                }
            }

            SkipWhitespace();
            if (position_ >= text_.size() || text_[position_] != ':') {
                return Fail("对象字段名后缺少冒号");
            }
            ++position_;

            Value item;
            if (!ParseValue(item)) {
                return false;
            }
            value.object.emplace_back(std::move(key), std::move(item));

            SkipWhitespace();
            if (position_ >= text_.size()) {
                return Fail("对象没有结束花括号");
            }
            if (text_[position_] == ',') {
                ++position_;
                continue;
            }
            if (text_[position_] == '}') {
                ++position_;
                --depth_;
                return true;
            }
            return Fail("对象字段之间缺少逗号");
        }
    }

    const std::string& text_;
    size_t position_ = 0;
    int depth_ = 0;
    std::string error_;
};

} // namespace

const Value* Value::Find(const std::string& key) const
{
    if (type != Type::Object) {
        return nullptr;
    }
    for (const auto& entry : object) {
        if (entry.first == key) {
            return &entry.second;
        }
    }
    return nullptr;
}

bool Value::IsInteger() const
{
    if (type != Type::Number || !std::isfinite(number)) {
        return false;
    }
    return std::floor(number) == number;
}

bool Value::AsInt(int& value) const
{
    if (!IsInteger()) {
        return false;
    }
    if (number < static_cast<double>((std::numeric_limits<int>::min)()) ||
        number > static_cast<double>((std::numeric_limits<int>::max)())) {
        return false;
    }
    value = static_cast<int>(number);
    return true;
}

bool Parse(const std::string& text, Value& value, std::string& error)
{
    value = Value{};
    Parser parser(text);
    return parser.ParseDocument(value, error);
}

std::string Quote(const std::string& text)
{
    static const char hex[] = "0123456789abcdef";
    std::string output;
    output.reserve(text.size() + 2);
    output.push_back('"');

    for (const unsigned char ch : text) {
        switch (ch) {
        case '"':
            output += "\\\"";
            break;
        case '\\':
            output += "\\\\";
            break;
        case '\b':
            output += "\\b";
            break;
        case '\f':
            output += "\\f";
            break;
        case '\n':
            output += "\\n";
            break;
        case '\r':
            output += "\\r";
            break;
        case '\t':
            output += "\\t";
            break;
        default:
            if (ch < 0x20) {
                output += "\\u00";
                output.push_back(hex[(ch >> 4) & 0x0F]);
                output.push_back(hex[ch & 0x0F]);
            } else {
                output.push_back(static_cast<char>(ch));
            }
            break;
        }
    }

    output.push_back('"');
    return output;
}

} // namespace mini_json

#include "spool_testaudio/Json.h"

#include <cmath>
#include <format>
#include <stdexcept>

namespace spool::testaudio
{
    void JsonWriter::beginObject()
    {
        beforeValue();
        text_ += '{';
        stack_.push_back({true, 0});
    }

    void JsonWriter::endObject()
    {
        if (stack_.empty() || !stack_.back().isObject || keyPending_)
            throw std::logic_error("JsonWriter: endObject without a matching beginObject");
        const bool empty = stack_.back().count == 0;
        stack_.pop_back();
        if (!empty)
            newline();
        text_ += '}';
        if (stack_.empty())
            text_ += '\n';
    }

    void JsonWriter::beginArray()
    {
        beforeValue();
        text_ += '[';
        stack_.push_back({false, 0});
    }

    void JsonWriter::endArray()
    {
        if (stack_.empty() || stack_.back().isObject)
            throw std::logic_error("JsonWriter: endArray without a matching beginArray");
        const bool empty = stack_.back().count == 0;
        stack_.pop_back();
        if (!empty)
            newline();
        text_ += ']';
        if (stack_.empty())
            text_ += '\n';
    }

    JsonWriter& JsonWriter::key(std::string_view name)
    {
        if (stack_.empty() || !stack_.back().isObject || keyPending_)
            throw std::logic_error("JsonWriter: a key belongs inside an object, before its value");
        if (stack_.back().count++ > 0)
            text_ += ',';
        newline();
        text_ += quote(name);
        text_ += ": ";
        keyPending_ = true;
        return *this;
    }

    void JsonWriter::value(std::string_view text)
    {
        beforeValue();
        text_ += quote(text);
    }

    void JsonWriter::value(double number)
    {
        if (!std::isfinite(number))
        {
            null();
            return;
        }
        beforeValue();
        text_ += std::format("{}", number); // the shortest text that reads back as the same double
    }

    void JsonWriter::value(std::int64_t number)
    {
        beforeValue();
        text_ += std::format("{}", number);
    }

    void JsonWriter::value(std::uint64_t number)
    {
        beforeValue();
        text_ += std::format("{}", number);
    }

    void JsonWriter::value(bool flag)
    {
        beforeValue();
        text_ += flag ? "true" : "false";
    }

    void JsonWriter::null()
    {
        beforeValue();
        text_ += "null";
    }

    std::string JsonWriter::quote(std::string_view text)
    {
        std::string out;
        out.reserve(text.size() + 2);
        out += '"';
        for (const char c : text)
        {
            switch (c)
            {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                    out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
                else
                    out += c; // UTF-8 passes through
            }
        }
        out += '"';
        return out;
    }

    // Commas and line breaks before a value: inside an object the key has done it; inside an array
    // the value does it itself.
    void JsonWriter::beforeValue()
    {
        if (stack_.empty())
        {
            if (!text_.empty())
                throw std::logic_error("JsonWriter: only one top-level value");
            return;
        }
        Level& level = stack_.back();
        if (level.isObject)
        {
            if (!keyPending_)
                throw std::logic_error("JsonWriter: a value inside an object needs a key");
            keyPending_ = false;
            return;
        }
        if (level.count++ > 0)
            text_ += ',';
        newline();
    }

    void JsonWriter::newline()
    {
        text_ += '\n';
        text_.append(2 * stack_.size(), ' ');
    }
}

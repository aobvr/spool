#pragma once

// A small JSON writer for the tools' reports: objects, arrays, strings, numbers, booleans and null,
// indented two spaces. Numbers are written in the shortest form that reads back to the same double;
// NaN and infinities, which JSON cannot express, are written as null.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace spool::testaudio
{
    class JsonWriter
    {
    public:
        void beginObject();
        void endObject();
        void beginArray();
        void endArray();

        // The key of the next member; only inside an object.
        JsonWriter& key(std::string_view name);

        void value(std::string_view text);
        void value(const char* text) { value(std::string_view(text)); }
        void value(double number);
        void value(std::int64_t number);
        void value(std::uint64_t number);
        void value(int number) { value(static_cast<std::int64_t>(number)); }
        void value(bool flag);
        void null();

        // key(name) then value(v).
        template <typename T>
        void member(std::string_view name, const T& v)
        {
            key(name);
            value(v);
        }

        // The document so far. Complete once every object and array is closed.
        [[nodiscard]] const std::string& str() const noexcept { return text_; }

        // A string as a JSON string literal, quotes included.
        [[nodiscard]] static std::string quote(std::string_view text);

    private:
        void beforeValue();
        void newline();

        struct Level
        {
            bool isObject = false;
            std::size_t count = 0;
        };

        std::string text_;
        std::vector<Level> stack_;
        bool keyPending_ = false;
    };
}

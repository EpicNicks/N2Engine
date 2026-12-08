#include "engine/scripting/LuaFieldAnnotations.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <sstream>

#include <nlohmann/json.hpp>

namespace N2Engine::Scripting
{
    namespace
    {
        constexpr std::string_view Tag = "---@field";

        bool IsSpace(const char c) { return c == ' ' || c == '\t' || c == '\r'; }

        bool IsWordChar(const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        }

        void SkipSpaces(std::string_view &text)
        {
            while (!text.empty() && IsSpace(text.front()))
            {
                text.remove_prefix(1);
            }
        }

        std::string_view TakeWord(std::string_view &text)
        {
            std::size_t length = 0;
            while (length < text.size() && IsWordChar(text[length]))
            {
                ++length;
            }
            const std::string_view word = text.substr(0, length);
            text.remove_prefix(length);
            return word;
        }

        bool Take(std::string_view &text, const std::string_view expected)
        {
            if (!text.starts_with(expected))
            {
                return false;
            }
            text.remove_prefix(expected.size());
            return true;
        }

        /// The text as valid UTF-8: it goes into JSON, and a comment can hold any bytes
        std::string Utf8(const std::string_view text)
        {
            const std::string quoted =
                nlohmann::json(std::string(text)).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            return nlohmann::json::parse(quoted).get<std::string>();
        }

        /// "a"|"b" (either quote), with |nil allowed among them
        bool TakeOptions(std::string_view &text, std::vector<std::string> &options)
        {
            while (true)
            {
                SkipSpaces(text);
                if (!text.empty() && (text.front() == '"' || text.front() == '\''))
                {
                    const std::size_t end = text.find(text.front(), 1);
                    if (end == std::string_view::npos || options.size() >= MaxLuaAnnotationOptions)
                    {
                        return false;
                    }
                    options.push_back(Utf8(text.substr(1, end - 1)));
                    text.remove_prefix(end + 1);
                }
                else if (!Take(text, "nil"))
                {
                    return false;
                }
                std::string_view rest = text;
                SkipSpaces(rest);
                if (!Take(rest, "|"))
                {
                    return !options.empty();
                }
                text = rest;
            }
        }

        std::optional<double> Number(const std::string_view text)
        {
            std::istringstream stream{std::string(text)};
            stream.imbue(std::locale::classic());
            double value = 0.0;
            if (!(stream >> value) || !std::isfinite(value))
            {
                return std::nullopt;
            }
            stream >> std::ws;
            return stream.eof() ? std::optional(value) : std::nullopt;
        }

        /// [min..max]; anything else in brackets is left to the tooltip
        std::optional<std::pair<double, double>> TakeRange(std::string_view &text)
        {
            if (!text.starts_with('['))
            {
                return std::nullopt;
            }
            const std::size_t close = text.find(']');
            const std::size_t dots = text.find("..");
            if (close == std::string_view::npos || dots == std::string_view::npos || dots > close)
            {
                return std::nullopt;
            }
            const auto low = Number(text.substr(1, dots - 1));
            const auto high = Number(text.substr(dots + 2, close - dots - 2));
            if (!low || !high || *low > *high)
            {
                return std::nullopt;
            }
            text.remove_prefix(close + 1);
            return std::pair(*low, *high);
        }

        void ParseLine(std::string_view line, std::map<std::string, LuaFieldAnnotation, std::less<>> &annotations)
        {
            SkipSpaces(line);
            if (!Take(line, Tag) || line.empty() || !IsSpace(line.front()))
            {
                return;
            }
            SkipSpaces(line);
            std::string_view name = TakeWord(line);
            if (name == "public" || name == "private" || name == "protected" || name == "package")
            {
                SkipSpaces(line);
                name = TakeWord(line);
            }
            Take(line, "?");
            if (name.empty() || line.empty() || !IsSpace(line.front()) || annotations.contains(name))
            {
                return;
            }
            SkipSpaces(line);

            LuaFieldAnnotation annotation;
            if (!line.empty() && (line.front() == '"' || line.front() == '\''))
            {
                if (!TakeOptions(line, annotation.options))
                {
                    return;
                }
            }
            else
            {
                annotation.type = std::string(TakeWord(line));
                if (annotation.type.empty())
                {
                    return;
                }
                Take(line, "?");
                Take(line, "|nil");
            }
            // Something stuck to the type (number[], a table<...>) is a type this doesn't read
            if (!line.empty() && !IsSpace(line.front()))
            {
                return;
            }
            SkipSpaces(line);
            annotation.range = TakeRange(line);
            SkipSpaces(line);
            Take(line, "#"); // LuaLS's own "the description starts here"
            SkipSpaces(line);
            while (!line.empty() && IsSpace(line.back()))
            {
                line.remove_suffix(1);
            }
            annotation.tooltip = Utf8(line.substr(0, MaxLuaAnnotationTooltipBytes));
            annotations.emplace(std::string(name), std::move(annotation));
        }

        void SetKind(FieldInfo &field, const FieldKind kind, const char *typeName)
        {
            field.kind = kind;
            field.typeName = typeName;
            field.limits = FieldInfo{}.limits;
            if (kind == FieldKind::Int)
            {
                field.limits = {static_cast<double>(std::numeric_limits<std::int64_t>::lowest()),
                                static_cast<double>(std::numeric_limits<std::int64_t>::max())};
            }
        }

        void ApplyType(FieldInfo &field, const LuaFieldAnnotation &annotation, const bool declaredType)
        {
            const std::string &type = annotation.type;
            const bool unknown = field.kind == FieldKind::Json && !declaredType;
            if (!annotation.options.empty())
            {
                if (field.kind == FieldKind::String || unknown)
                {
                    SetKind(field, FieldKind::Enum, "string");
                    field.enumOptions = annotation.options;
                }
            }
            else if (type == "Color")
            {
                // A vector keeps its own JSON (typeName says which) and is shown as a colour
                if (field.kind == FieldKind::Vector3 || field.kind == FieldKind::Vector4)
                {
                    field.kind = FieldKind::Color;
                }
                else if (unknown)
                {
                    SetKind(field, FieldKind::Color, "Color");
                }
            }
            else if (type == "number" || type == "float")
            {
                // `speed = 5` is an integer to Lua; the comment says any number will do
                if (unknown || (field.kind == FieldKind::Int && !declaredType))
                {
                    SetKind(field, FieldKind::Float, "float");
                }
            }
            else if (unknown)
            {
                if (type == "integer" || type == "int")
                {
                    SetKind(field, FieldKind::Int, "int");
                }
                else if (type == "boolean" || type == "bool")
                {
                    SetKind(field, FieldKind::Bool, "bool");
                }
                else if (type == "string")
                {
                    SetKind(field, FieldKind::String, "string");
                }
                else if (type == "Vector2")
                {
                    SetKind(field, FieldKind::Vector2, "Vector2");
                }
                else if (type == "Vector3")
                {
                    SetKind(field, FieldKind::Vector3, "Vector3");
                }
                else if (type == "Vector4")
                {
                    SetKind(field, FieldKind::Vector4, "Vector4");
                }
            }
        }
    }

    std::map<std::string, LuaFieldAnnotation, std::less<>> ParseLuaFieldAnnotations(const std::string_view source)
    {
        std::map<std::string, LuaFieldAnnotation, std::less<>> annotations;
        std::size_t start = 0;
        while (start < source.size())
        {
            const std::size_t end = std::min(source.find('\n', start), source.size());
            ParseLine(source.substr(start, end - start), annotations);
            start = end + 1;
        }
        return annotations;
    }

    void ApplyLuaFieldAnnotations(std::vector<FieldInfo> &fields, const DeclarationResult &declaration,
                                  const std::string_view source)
    {
        const auto annotations = ParseLuaFieldAnnotations(source);
        for (FieldInfo &field : fields)
        {
            const auto found = annotations.find(field.name);
            if (found == annotations.end())
            {
                continue;
            }
            const auto declared = std::ranges::find(declaration.fields, field.name, &DeclaredField::name);
            const bool declaredType = declared != declaration.fields.end() && !declared->declaredType.empty();
            ApplyType(field, found->second, declaredType);
            if (found->second.range && (field.kind == FieldKind::Int || field.kind == FieldKind::Float))
            {
                field.range = found->second.range;
            }
            field.tooltip = found->second.tooltip;
        }
    }
}

#pragma once
#include "model.hpp"
#include <cwctype>

namespace clashy {
enum class Token { comment, string, keyword, name, number };

// Highlight one paragraph at a time. Positions use the editor's own code units.
void highlight_line(wstring_view line, OverwriteMode mode, auto mark) {
    constexpr wstring_view keywords =
        L" async await break case catch class const continue debugger default delete do else export extends "
        L"false finally for from function get if import in instanceof let new null of return set static super "
        L"switch this throw true try typeof undefined var void while with yield ";
    bool js = mode == OverwriteMode::javascript;
    for (size_t i = 0; i < line.size();) {
        auto start = i;
        auto c = line[i++];
        if (std::iswspace(c)) continue;
        if ((!js && c == '#' && (!start || std::iswspace(line[start-1]))) ||
            (js && c == '/' && line.substr(i).starts_with('/'))) {
            mark(start, line.size(), Token::comment);
            break;
        }
        if (js && c == '/' && line.substr(i).starts_with('*')) {
            auto end = line.find(L"*/", i + 1);
            i = end == line.npos ? line.size() : end + 2;
            mark(start, i, Token::comment);
        } else if (c == '"' || c == '\'' || (js && c == L'`')) {
            while (i < line.size()) {
                auto next = line[i++];
                if (next == c) break;
                if (next == '\\' && i < line.size()) ++i;
            }
            mark(start, i, Token::string);
        } else if (!js) {
            if (wstring_view(L"{[,]}:").find(c) != line.npos) continue;
            while (i < line.size() && wstring_view(L" \t:,{}[]").find(line[i]) == line.npos) ++i;
            auto word = line.substr(start, i - start);
            if (i < line.size() && line[i] == ':') mark(start, i, Token::name);
            else if (word == L"true" || word == L"false" || word == L"null" || word == L"~" ||
                     c == '&' || c == '*' || c == '!') mark(start, i, Token::keyword);
            else if (std::iswdigit(c)) mark(start, i, Token::number);
        } else if (std::iswalnum(c) || c == '_' || c == '$') {
            while (i < line.size() && (std::iswalnum(line[i]) || line[i] == '_' || line[i] == '$')) ++i;
            auto word = line.substr(start, i - start);
            auto next = line.find_first_not_of(L" \t", i);
            if (std::iswdigit(c)) mark(start, i, Token::number);
            else if (word.size() <= 10 && keywords.find(L" " + wstring(word) + L" ") != line.npos)
                mark(start, i, Token::keyword);
            else if (next != line.npos && (line[next] == '(' || line[next] == ':')) mark(start, i, Token::name);
        }
    }
}
}

#include "stubgen.hpp"
#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <stdexcept>
// #define DEBUG
// #define MOD_PREFIX

// Recognise a linkpy stub header by suffix and return its module name (the part
// before the suffix), or "" if it is not one. Both the Python (.py.h) and Lua
// (.lua.h) suffixes are accepted; the generated stub keeps the same infix, so a
// <mod>.py.h yields <mod>.py.c and a <mod>.lua.h yields <mod>.lua.c, which is
// exactly what dwarfmap's decl-file filter looks for.
std::string stub_module_name(const std::string &filename)
{
    for (const std::string suffix : {".py.h", ".lua.h"})
    {
        if (filename.size() > suffix.size() &&
            filename.compare(filename.size() - suffix.size(), suffix.size(), suffix) == 0)
            return filename.substr(0, filename.size() - suffix.size());
    }
    return "";
}

// A stub header's text on one line, without comments.
std::string header_text(const std::string &filepath)
{
    std::ifstream file(filepath);
#ifdef DEBUG
    if (!file.is_open())
        std::cerr << "Failed to open file: " << filepath << std::endl;
#endif

    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());

    // Remove comments and directives, and normalize whitespace
    content = std::regex_replace(content, std::regex("/\\*[\\s\\S]*?\\*/"), "");
    content = std::regex_replace(content, std::regex("//.*"), "");
    content = std::regex_replace(content, std::regex("(^|\n)[ \t]*#([^\\\\\n]|\\\\\n|\\\\.)*"), "$1");
    content = std::regex_replace(content, std::regex("\\)\\s*LINKPY_TAKES_HANDLES\\b"), ")");
    std::replace(content.begin(), content.end(), '\n', ' ');
    return content;
}

std::vector<std::string> extractSignatures(const std::string &content)
{
    std::vector<std::string> signatures;

    // Match function declarations
    std::regex funcPattern(R"((extern)\s+[\w\*&:<>\s]+\s+[\w:]+\s*\([^;{]*\)\s*;)");

    auto words_begin = std::sregex_iterator(content.begin(), content.end(), funcPattern);
    auto words_end = std::sregex_iterator();

    for (std::sregex_iterator i = words_begin; i != words_end; ++i)
    {
        std::string signature = (*i).str();
        signature = std::regex_replace(signature, std::regex("\\s*;"), "");
        signature = std::regex_replace(signature, std::regex("extern"), "");
        signature = std::regex_replace(signature, std::regex("\\s+"), " ");
        signatures.push_back(signature);
    }

    return signatures;
}

// The names of a header's function typedefs: typedef <type> <name>(<parameters>);
std::vector<std::string> function_types(const std::string &content)
{
    static const std::regex pattern(R"(\btypedef\s+[\w\*\s]*[\s\*](\w+)\s*\(\s*(?![\s\*])[^;{]*\)\s*;)");
    std::vector<std::string> names;
    for (std::sregex_iterator i(content.begin(), content.end(), pattern), end; i != end; ++i)
        names.push_back((*i)[1]);
    return names;
}

std::vector<std::string> typed_names(const std::string &content)
{
    std::vector<std::string> names;
    for (const Declaration &declared : declarations(content).names)
        if (declared.is_extern && !declared.is_prototype)
            names.push_back(declared.name);
    return names;
}

// The text without each `word` and the parentheses after it.
static std::string without(std::string text, const std::string &word)
{
    for (std::size_t at; (at = text.find(word)) != std::string::npos;)
    {
        std::size_t end = text.find_first_not_of(' ', at + word.size());
        if (end != std::string::npos && text[end] == '(')
            for (int depth = 0; end < text.size(); ++end)
                if ((depth += text[end] == '(' ? 1 : text[end] == ')' ? -1 : 0) == 0)
                {
                    ++end;
                    break;
                }
        text.replace(at, end == std::string::npos ? end : end - at, " ");
    }
    return text;
}

// A struct, union or enum that is defined where it is used, by its name alone.
static std::string without_bodies(std::string text)
{
    for (std::size_t open; (open = text.find('{')) != std::string::npos;)
    {
        std::size_t close = open;
        for (int depth = 0; close < text.size(); ++close)
            if ((depth += text[close] == '{' ? 1 : text[close] == '}' ? -1 : 0) == 0)
                break;
        static const std::regex unnamed(R"(.*\b(struct|union|enum)\s*)");
        const bool has_tag = !std::regex_match(text.substr(0, open), unnamed);
        text.replace(open, close == text.size() ? std::string::npos : close + 1 - open, has_tag ? " " : " _ ");
    }
    return text;
}

static void read_declaration(std::string text, Declarations &found)
{
    static const std::regex spaces(R"(\s+)"), edges("^ | $"), unlinked(R"((typedef|static|inline|__inline|__inline__|_Static_assert|static_assert)\b.*|(struct|union|enum) \w+)"),
        first(R"(.*[\w\*] ?\b(\w+) ?(?:\[[^\]]*\] ?)*)"), next(R"([ \*]*\b(\w+) ?(?:\[[^\]]*\] ?)*)"),
        to_function(R"([\w \*]*\w[ \*]*\( ?\* ?(\w+) ?\) ?\(.*\))");
    text = std::regex_replace(std::regex_replace(text, spaces, " "), edges, "");
    if (!text.starts_with("typedef "))
        text = std::regex_replace(std::regex_replace(without_bodies(text), spaces, " "), edges, "");
    const bool is_extern = text.starts_with("extern ");
    if (is_extern)
        text.erase(0, 7);
    if (text.empty() || std::regex_match(text, unlinked))
        return;
    std::smatch match;
    const std::size_t open = text.find('(');
    if (open == std::string::npos)
    {
        std::vector<std::string> names;
        std::istringstream declarators(text);
        for (std::string one; std::getline(declarators, one, ',');)
            if (std::regex_match(one, match, names.empty() ? first : next))
                names.push_back(match[1]);
            else
                return found.unread.push_back(text);
        for (std::string &name : names)
            found.names.push_back({std::move(name), is_extern, false});
        return;
    }
    std::size_t close = open;
    for (int depth = 0; close < text.size(); ++close)
        if ((depth += text[close] == '(' ? 1 : text[close] == ')' ? -1 : 0) == 0)
            break;
    const std::string head = text.substr(0, open);
    if (close + 1 == text.size() && std::regex_match(head, match, first))
        found.names.push_back({match[1], is_extern, true});
    else if (is_extern && std::regex_match(text, match, to_function))
        found.names.push_back({match[1], is_extern, true});
    else
        found.unread.push_back(text);
}

Declarations declarations(const std::string &preprocessed)
{
    static const std::regex in_cxx(R"rx(\bextern\s*"C"\s*\{)rx");
    std::string text = std::regex_replace(preprocessed, in_cxx, " ");
    for (const char *word : {"__attribute__", "__asm__", "__extension__"})
        text = without(std::move(text), word);
    Declarations found;
    std::string one;
    int depth = 0;
    for (char c : text)
    {
        depth += c == '{' || c == '(' ? 1 : c == '}' || c == ')' ? -1 : 0;
        // The end of a function's body, which has no semicolon.
        const bool body = c == '}' && depth == 0 && one.find('(') < one.find('{');
        if ((c == ';' && depth == 0) || body)
        {
            if (!body)
                read_declaration(one, found);
            one.clear();
        }
        else
            one += c;
    }
    return found;
}

std::string kept_name(const std::string &name)
{
    return std::format("static __attribute__((used)) __typeof__({0}) *linkpy_name_{0};\n", name);
}

void gen_stubs(const std::string &filepath, const std::string &header, std::vector<FunLinkEntry> &signatures,
               const std::vector<std::string> &types, const std::vector<std::string> &typed)
{
    std::ofstream out(filepath);
    if (!out.is_open())
    {
#ifdef DEBUG
        std::cerr << "Failed to open file for writing: " << filepath << std::endl;
#endif
        return;
    }
    out << std::format(R"(#include "{}"
#include <stdio.h>
#include <stdlib.h>
)",
                       header);

    for (const auto &sig : signatures)
    {
#ifdef MOD_PREFIX
        std::string name = sig.module_name + "_" + sig.name;
#else
        const std::string &name = sig.name;
#endif
        out << std::format(R"(__attribute__((noinline)) {} {}({})
{{
    fprintf(stderr, "OOPS: forgot to load auditor!\n");
    abort();
}}
)",
                           sig.return_type, name, sig.params_decl());
    }
    // linkpy.h's. Weak: every module of a stub library has one.
    if (header.ends_with(".py.h"))
        out << R"(#undef linkpy_release
__attribute__((weak, noinline)) void linkpy_release(void (*fn)(void))
{
    (void) fn;
    fprintf(stderr, "OOPS: forgot to load auditor!\n");
    abort();
}
__attribute__((weak, noinline)) void linkpy_raise(const char *message)
{
    (void) message;
    fprintf(stderr, "OOPS: forgot to load auditor!\n");
    abort();
}
)";
    if (!header.ends_with(".py.h"))
        return;
    // linkpy_dlfcn.h's. The variables keep the types in the DWARF.
    out << "#ifdef LINKPY_DLFCN_H\n";
    for (const char *function : {"void *linkpy_module_open(const char *name, int flags)", "int linkpy_module_close(void *handle)",
                                 "int linkpy_is_handle(void *handle)", "void *linkpy_symbol(void *handle, const char *name)",
                                 "void *linkpy_cast_symbol(void *symbol, const char *type)", "char *linkpy_error(void)",
                                 "int linkpy_python_home(const char *home)"})
        out << "__attribute__((weak, noinline)) " << function << R"(
{
    fprintf(stderr, "OOPS: forgot to load auditor!\n");
    abort();
}
)";
    for (const std::string &type : types)
        out << std::format("static __attribute__((used)) {0} *linkpy_type_{0};\n", type);
    for (const std::string &name : typed)
        out << kept_name(name);
    out << "#endif\n";
}

// Uniqtype mode: one naked function per declaration whose whole body jumps
// through its slot, which the callee runtime fills with a libffi closure.
// Naked, as a C tail call would copy a by-value struct passed on the stack
// and call. first is the declaration's slot index, global across modules.
// The definitions carry the DWARF allocscc turns into each one's uniqtype,
// so an empty parameter list is written (void): () is unprototyped.
// optimize("O1"): at -O0, GCC copies the hidden pointer of a struct
// returned in memory into %rdx before the asm, even in a naked function,
// clobbering a parameter passed there.
void gen_uq_stubs(const std::string &filepath, const std::string &header,
                  const std::vector<FunLinkEntry> &signatures, std::size_t first)
{
    std::ofstream out(filepath);
    out << std::format("#include \"{}\"\n#include \"uqstub.h\"\n", header);
    for (std::size_t i = 0; i < signatures.size(); ++i)
    {
        const FunLinkEntry &sig = signatures[i];
        std::string params = sig.params_decl();
        out << std::format(R"c(__attribute__((naked, optimize("O1"))) {} {}({})
{{
    __asm__ volatile("jmp *__linkpy_uq_slots+{}(%rip)");
}}
)c",
                           sig.return_type, sig.name, params.empty() ? "void" : params, 8 * (first + i));
    }
    if (!out)
        throw std::runtime_error("cannot write " + filepath);
}

// The slots, the descriptors linkpy_uq_bind types and fills them from, and
// the constructor handing them over. The slots are hidden: the stubs reach
// them PC-relative, with no GOT load in the jump. Each starts at a lazy
// thunk, which tells linkpy_uq_lazy its slot: a dlopen()ed library is bound
// at its first call (uqcore.hpp's defer).
void gen_uq_init(const std::string &filepath, const std::vector<std::string> &headers,
                 const std::vector<FunLinkEntry> &fns)
{
    std::ofstream out(filepath);
    for (const auto &h : headers)
        out << std::format("#include \"{}\"\n", h);
    out << "#include \"uqstub.h\"\n\n";
    std::string lazies;
    for (std::size_t i = 0; i < fns.size(); ++i)
    {
        out << std::format(R"c(__attribute__((naked)) static void linkpy_uq_lazy_{}(void)
{{
    __asm__ volatile("lea __linkpy_uq_slots+{}(%rip), %r11\n\tjmp *linkpy_uq_lazy@GOTPCREL(%rip)");
}}
)c",
                           i, 8 * i);
        lazies += std::format("{}(void *) linkpy_uq_lazy_{}", i ? ", " : "", i);
    }
    out << std::format(R"(
__attribute__((visibility("hidden"))) void *__linkpy_uq_slots[{}] = {{{}}};
const int linkpy_uniqtype_mode = 1;

static const struct linkpy_uq_fn fns[] = {{
)",
                       std::max<std::size_t>(fns.size(), 1), lazies);
    for (std::size_t i = 0; i < fns.size(); ++i)
        out << std::format("    {{\"{}\", \"{}\", (void *) {}, &__linkpy_uq_slots[{}]}},\n",
                           fns[i].name, fns[i].module_name, fns[i].name, i);
    out << std::format(R"(}};

__attribute__((constructor)) static void linkpy_uq_init(void)
{{
    linkpy_uq_bind(fns, {});
}}
)",
                       fns.size());
    // Off, for the reason in generate() (linkgen.cpp).
    // out << handle_callees_code(fns);
    if (!out)
        throw std::runtime_error("cannot write " + filepath);
}

const std::string get_function_name(const std::string &signature, const std::string &module_name)
{
    std::regex namePattern(R"((\w+)\s*\([^;{]*\))");
    std::smatch match;
    if (std::regex_search(signature, match, namePattern))
    {
#ifndef MOD_PREFIX
        if (match[1].str().find(module_name + "_") == 0)
        {
            std::cerr << "Module name prefix found in function name" << std::endl;
            throw std::runtime_error("Module name prefix found in function name");
        }
        return match[1].str();
#else
        std::string functionName = match[1].str();
        if (!functionName.find(module_name + "_") == 0)
        {
            std::cerr << "Module name prefix not found in function name" << std::endl;
            throw std::runtime_error("Module name prefix not found in function name");
        }
        functionName = functionName.substr(module_name.length() + 1);
#endif
    }
    return "";
}

const std::string get_function_return_type(const std::string &signature)
{
    // The return type is everything preceding the function name, which is the
    // last identifier before the parameter list '('. Capturing the whole span
    // (rather than just the single word before the name) preserves multi-word
    // return types such as `struct HelloWorld` or `unsigned int`.
    std::size_t paren = signature.find('(');
    if (paren == std::string::npos)
        return "";

    std::string head = signature.substr(0, paren);
    while (!head.empty() && std::isspace(static_cast<unsigned char>(head.back())))
        head.pop_back();

    std::size_t name_start = head.find_last_of(" \t");
    if (name_start == std::string::npos)
        return "";

    std::string returnType = head.substr(0, name_start);
    while (!returnType.empty() && std::isspace(static_cast<unsigned char>(returnType.back())))
        returnType.pop_back();
    std::size_t first = returnType.find_first_not_of(" \t");
    if (first == std::string::npos)
        return "";
    return returnType.substr(first);
}

const std::string get_function_parameters(const std::string &signature)
{
    std::regex paramPattern(R"(\(([^)]+)\))");
    std::smatch match;
    if (std::regex_search(signature, match, paramPattern))
    {
        return match[1].str();
    }
    return "";
}

std::vector<FunLinkEntry> gen_lmap(const std::string &module, const std::vector<std::string> &signatures)
{
    std::vector<FunLinkEntry> ret;
    ret.reserve(signatures.size());
    for (const auto &sig : signatures)
    {
        std::vector<std::pair<std::string, std::string>> params;
        std::string paramStr = get_function_parameters(sig);

        auto trim = [](std::string s) -> std::string {
            std::size_t b = s.find_first_not_of(" \t");
            if (b == std::string::npos)
                return "";
            return s.substr(b, s.find_last_not_of(" \t") - b + 1);
        };

        std::istringstream iss(paramStr);
        std::string one;
        while (std::getline(iss, one, ','))
        {
            one = trim(one);
            if (one.empty())
                continue;
            // The parameter name is the last whitespace-separated token; the
            // rest is the (possibly multi-word) type, e.g. "struct HelloWorld hw".
            std::size_t sp = one.find_last_of(" \t");
            if (sp == std::string::npos)
                continue; // a bare type with no name — skip
            params.emplace_back(trim(one.substr(0, sp)), one.substr(sp + 1));
        }
        FunLinkEntry entry(module, get_function_name(sig, module), get_function_return_type(sig), params);
        ret.push_back(entry);
    }
    return ret;
}

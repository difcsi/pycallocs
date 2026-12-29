#include "dwarfmap.hpp"

#include <elfutils/libdw.h>
#include <dwarf.h>

#include <fcntl.h>
#include <unistd.h>

#include <filesystem>
#include <string>
#include <vector>
#include <utility>
#include <set>
#include <algorithm>

// #define DEBUG
#ifdef DEBUG
#include <iostream>
#endif

namespace {

// Reconstruct the C spelling of a type from its DWARF DIE, so the generated
// trampoline declarations match what the .lmap path used to emit (e.g. "int",
// "float", "struct HelloWorld", "const char *"). Qualifiers and pointers are
// peeled recursively via the DIE's own DW_AT_type.
std::string type_name(Dwarf_Die *die);

// The typedef naming an unnamed type directly, for a chain of typedefs starting at `die`.
std::string typedef_of_unnamed(Dwarf_Die *die)
{
    std::string name;
    Dwarf_Die t = *die;
    for (;;)
    {
        if (dwarf_tag(&t) == DW_TAG_typedef)
        {
            const char *n = dwarf_diename(&t);
            name = n ? n : "";
        }
        Dwarf_Attribute attr;
        Dwarf_Die next;
        const int tag = dwarf_tag(&t);
        if ((tag != DW_TAG_typedef && tag != DW_TAG_const_type && tag != DW_TAG_volatile_type)
            || dwarf_attr(&t, DW_AT_type, &attr) == nullptr || dwarf_formref_die(&attr, &next) == nullptr)
            return name.empty() ? "void" : name;
        t = next;
    }
}

// The C type referenced by `owner`'s DW_AT_type, or "void" when absent (a
// subprogram with no DW_AT_type returns void; a pointer with none is void*).
std::string referenced_type(Dwarf_Die *owner)
{
    Dwarf_Attribute attr;
    if (dwarf_attr(owner, DW_AT_type, &attr) == nullptr)
        return "void";
    Dwarf_Die target;
    if (dwarf_formref_die(&attr, &target) == nullptr)
        return "void";
    return type_name(&target);
}

std::string type_name(Dwarf_Die *die)
{
    switch (dwarf_tag(die))
    {
    case DW_TAG_typedef:
    {
        const char *n = dwarf_diename(die);
        // The linkstub knows a struct, union or enum by its tag, not by its typedefs.
        Dwarf_Die t;
        if (dwarf_peel_type(die, &t) == 0)
        {
            const int tag = dwarf_tag(&t);
            const char *tn = dwarf_diename(&t);
            if (tag == DW_TAG_structure_type || tag == DW_TAG_union_type || tag == DW_TAG_enumeration_type)
            {
                if (tn != nullptr && (n == nullptr || std::string(tn) != n))
                    return type_name(&t);
                if (tn == nullptr)
                    return typedef_of_unnamed(die);
            }
        }
        return n ? n : "void";
    }
    case DW_TAG_base_type:
    {
        const char *n = dwarf_diename(die);
        return n ? n : "void";
    }
    case DW_TAG_structure_type:
    {
        const char *n = dwarf_diename(die);
        return n ? std::string("struct ") + n : "void";
    }
    case DW_TAG_union_type:
    {
        const char *n = dwarf_diename(die);
        return n ? std::string("union ") + n : "void";
    }
    case DW_TAG_enumeration_type:
    {
        const char *n = dwarf_diename(die);
        return n ? std::string("enum ") + n : "void";
    }
    case DW_TAG_pointer_type:
        return referenced_type(die) + " *";
    case DW_TAG_const_type:
        return "const " + referenced_type(die);
    case DW_TAG_volatile_type:
        return "volatile " + referenced_type(die);
    default:
    {
        const char *n = dwarf_diename(die);
        return n ? n : "void";
    }
    }
}

// Derive the scripting module name from a DWARF decl-file path the way the
// .lmap path derived it from the stub-header filename: take the basename up to
// the first '.', so "mytest.py.c"/"mytest.py.h" and "mytest.lua.c"/"mytest.lua.h"
// all map to "mytest".
std::string module_from_decl_file(const char *decl_file)
{
    std::string base = std::filesystem::path(decl_file).filename().string();
    std::size_t dot = base.find('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

// True when `decl_file` belongs to a linkpy stub header/source (contains ".py."
// for Python or ".lua." for Lua), which is how we tell our generated functions
// apart from anything else the compiler may have emitted DWARF for. A stub
// library is single-language, so either marker identifies one of ours.
bool is_stub_decl_file(const char *decl_file)
{
    if (decl_file == nullptr)
        return false;
    std::string s(decl_file);
    return s.find(".py.") != std::string::npos ||
           s.find(".lua.") != std::string::npos;
}

// The language marker is_stub_decl_file matched: "py", "lua", or "" when the
// decl-file is not one of ours. Kept on FunLinkEntry::lang so the auditor can
// verify the stub library is single-language (and pick the callee marshaller).
std::string lang_from_decl_file(const char *decl_file)
{
    if (decl_file == nullptr)
        return "";
    std::string s(decl_file);
    if (s.find(".py.") != std::string::npos)
        return "py";
    if (s.find(".lua.") != std::string::npos)
        return "lua";
    return "";
}

// If `owner`'s DW_AT_type denotes a struct passed/returned by value (peeling
// any const/volatile/typedef wrappers, but NOT pointers — those only need a
// forward declaration), copy that structure DIE into `out` and return true.
bool struct_type_of(Dwarf_Die *owner, Dwarf_Die *out)
{
    Dwarf_Attribute attr;
    if (dwarf_attr(owner, DW_AT_type, &attr) == nullptr)
        return false;
    Dwarf_Die t;
    if (dwarf_formref_die(&attr, &t) == nullptr)
        return false;
    for (;;)
    {
        switch (dwarf_tag(&t))
        {
        case DW_TAG_structure_type:
            *out = t;
            return true;
        case DW_TAG_const_type:
        case DW_TAG_volatile_type:
        case DW_TAG_typedef:
        {
            Dwarf_Attribute inner;
            if (dwarf_attr(&t, DW_AT_type, &inner) == nullptr)
                return false;
            if (dwarf_formref_die(&inner, &t) == nullptr)
                return false;
            continue;
        }
        default:
            return false;
        }
    }
}

// The spelling of a struct member. A fixed-size array member is `elem name[N]`
// in C, bounds after the name, so the dimensions come back separately for the
// emitter to append to the field name; any other member gets its ordinary
// type spelling and an empty suffix.
static void member_type_and_dims(Dwarf_Die *member, std::string &type, std::string &dims)
{
    dims.clear();
    Dwarf_Attribute attr;
    Dwarf_Die t;
    if (dwarf_attr(member, DW_AT_type, &attr) == nullptr
        || dwarf_formref_die(&attr, &t) == nullptr
        || dwarf_tag(&t) != DW_TAG_array_type)
    {
        type = referenced_type(member);
        return;
    }
    type = referenced_type(&t); // the element type
    Dwarf_Die sub;
    if (dwarf_child(&t, &sub) != 0)
        return;
    do
    {
        if (dwarf_tag(&sub) != DW_TAG_subrange_type)
            continue;
        Dwarf_Attribute a;
        Dwarf_Word n = 0;
        Dwarf_Sword sn = 0;
        if (dwarf_attr_integrate(&sub, DW_AT_count, &a) != nullptr
            && dwarf_formudata(&a, &n) == 0)
            dims += "[" + std::to_string(n) + "]";
        else if (dwarf_attr_integrate(&sub, DW_AT_upper_bound, &a) != nullptr
                 && dwarf_formudata(&a, &n) == 0)
            dims += "[" + std::to_string(n + 1) + "]";
        else if (dwarf_attr_integrate(&sub, DW_AT_upper_bound, &a) != nullptr
                 && dwarf_formsdata(&a, &sn) == 0)
            dims += "[" + std::to_string(sn + 1) + "]";
        else
            dims += "[]";
    } while (dwarf_siblingof(&sub, &sub) == 0);
}

// `owner`'s type without typedefs and qualifiers; false for void.
bool peeled_type(Dwarf_Die *owner, Dwarf_Die *out)
{
    Dwarf_Attribute attr;
    Dwarf_Die t;
    return dwarf_attr(owner, DW_AT_type, &attr) != nullptr && dwarf_formref_die(&attr, &t) != nullptr
        && dwarf_peel_type(&t, out) == 0;
}

std::vector<Dwarf_Die> children(Dwarf_Die *die, int tag)
{
    std::vector<Dwarf_Die> found;
    Dwarf_Die child;
    if (dwarf_child(die, &child) == 0)
        do
            if (dwarf_tag(&child) == tag)
                found.push_back(child);
        while (dwarf_siblingof(&child, &child) == 0);
    return found;
}

std::string die_name(Dwarf_Die *die)
{
    const char *n = dwarf_diename(die);
    return n ? n : "";
}

// The function type a pointer type points to.
bool pointed_function(Dwarf_Die *type, Dwarf_Die *out)
{
    return dwarf_tag(type) == DW_TAG_pointer_type && peeled_type(type, out)
        && dwarf_tag(out) == DW_TAG_subroutine_type;
}

// The tag's enum and the union of a tagged struct: a struct of just those two.
bool tagged_parts(Dwarf_Die *type, Dwarf_Die *tag, Dwarf_Die *arms)
{
    if (dwarf_tag(type) != DW_TAG_structure_type)
        return false;
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    return members.size() == 2 && peeled_type(&members[0], tag) && dwarf_tag(tag) == DW_TAG_enumeration_type
        && peeled_type(&members[1], arms) && dwarf_tag(arms) == DW_TAG_union_type;
}

std::string enumerator_value(Dwarf_Die *enumerator)
{
    Dwarf_Attribute attr;
    if (dwarf_attr(enumerator, DW_AT_const_value, &attr) == nullptr)
        return "";
    const unsigned form = dwarf_whatform(&attr);
    Dwarf_Sword s;
    Dwarf_Word u;
    if (form == DW_FORM_sdata || form == DW_FORM_implicit_const)
        return dwarf_formsdata(&attr, &s) == 0 ? std::to_string(s) : "";
    return dwarf_formudata(&attr, &u) == 0 ? std::to_string(u) : "";
}

// `owner`'s type in C++ without naming one the linkstub does not define: an
// enum is its integer type, and a pointer that is no string goes by address.
std::string cxx_type(Dwarf_Die *owner)
{
    Dwarf_Die t, pointee;
    if (!peeled_type(owner, &t))
        return "void";
    switch (dwarf_tag(&t))
    {
    case DW_TAG_base_type:
        return die_name(&t) == "_Bool" ? "bool" : die_name(&t);
    case DW_TAG_enumeration_type:
        if (dwarf_hasattr(&t, DW_AT_type))
            return cxx_type(&t);
        switch (dwarf_bytesize(&t))
        {
        case 1: return "unsigned char";
        case 2: return "unsigned short";
        case 8: return "unsigned long";
        default: return "unsigned int";
        }
    case DW_TAG_pointer_type:
        return peeled_type(&t, &pointee) && die_name(&pointee) == "char" ? "const char *" : "void *";
    default:
        return referenced_type(owner);
    }
}

// The declaration of `name` with `owner`'s type, as (all before the name, the
// name and all after it). Enums, unions and structs are written out in place.
std::pair<std::string, std::string> declaration(Dwarf_Die *owner, const std::string &name)
{
    Dwarf_Die t, fn, pointee;
    if (!peeled_type(owner, &t))
        return {"void", name};
    std::string text;
    int count = 0;
    switch (dwarf_tag(&t))
    {
    case DW_TAG_enumeration_type:
        // Not under their own names, which C++ or Python.h may use.
        for (Dwarf_Die &e : children(&t, DW_TAG_enumerator))
            text += (text.empty() ? "" : ", ") + ("e" + std::to_string(count++)) + " = " + enumerator_value(&e);
        return {"enum : " + cxx_type(owner) + " { " + text + " }", name};
    case DW_TAG_union_type:
    case DW_TAG_structure_type:
        for (Dwarf_Die &m : children(&t, DW_TAG_member))
        {
            const auto [before, after] = declaration(&m, die_name(&m));
            text += before + (before.ends_with("(*") ? "" : " ") + after + "; ";
        }
        return {(dwarf_tag(&t) == DW_TAG_union_type ? "union { " : "struct { ") + text + "}", name};
    case DW_TAG_pointer_type:
        if (!pointed_function(&t, &fn))
            return {(peeled_type(&t, &pointee) ? type_name(&pointee) : "void") + " *", name};
        for (Dwarf_Die &p : children(&fn, DW_TAG_formal_parameter))
            text += (text.empty() ? "" : ", ") + cxx_type(&p);
        return {cxx_type(&fn) + " (*", name + ")(" + (text.empty() ? "void" : text) + ")"};
    default:
        return {cxx_type(owner), name};
    }
}

// Whether a value of `owner`'s type has a union in it, not following pointers.
bool contains_union(Dwarf_Die *owner)
{
    Dwarf_Die t;
    if (!peeled_type(owner, &t))
        return false;
    switch (dwarf_tag(&t))
    {
    case DW_TAG_union_type:
        return true;
    case DW_TAG_array_type:
        return contains_union(&t);
    case DW_TAG_structure_type:
        for (Dwarf_Die &m : children(&t, DW_TAG_member))
            if (contains_union(&m))
                return true;
        return false;
    default:
        return false;
    }
}

// The first bit-field in a struct or union, "" for none.
std::string bit_field(Dwarf_Die *type)
{
    for (Dwarf_Die &m : children(type, DW_TAG_member))
    {
        Dwarf_Die t;
        if (dwarf_hasattr(&m, DW_AT_bit_size))
            return die_name(&m);
        if (peeled_type(&m, &t) && (dwarf_tag(&t) == DW_TAG_structure_type || dwarf_tag(&t) == DW_TAG_union_type))
            if (const std::string inner = bit_field(&t); !inner.empty())
                return inner;
    }
    return "";
}

// Whether a type is laid out as its members' types alone say, which is all
// the linkstub's definition of it has to go by. Sets its size and alignment.
bool default_layout(Dwarf_Die *type, Dwarf_Word &size, Dwarf_Word &align)
{
    const int tag = dwarf_tag(type), bytes = dwarf_bytesize(type);
    if (tag != DW_TAG_structure_type && tag != DW_TAG_union_type)
    {
        size = align = bytes > 0 ? bytes : sizeof(void *);
        return true;
    }
    size = 0;
    align = 1;
    for (Dwarf_Die &m : children(type, DW_TAG_member))
    {
        Dwarf_Die t;
        Dwarf_Attribute attr;
        Dwarf_Word member_size, member_align, at = 0;
        if (!peeled_type(&m, &t) || !default_layout(&t, member_size, member_align))
            return false;
        if (dwarf_attr(&m, DW_AT_data_member_location, &attr) != nullptr && dwarf_formudata(&attr, &at) != 0)
            return false;
        const Dwarf_Word offset = tag == DW_TAG_union_type ? 0 : (size + member_align - 1) / member_align * member_align;
        if (at != offset)
            return false;
        size = std::max(size, offset + member_size);
        align = std::max(align, member_align);
    }
    size = (size + align - 1) / align * align;
    return bytes >= 0 && size == static_cast<Dwarf_Word>(bytes);
}

// What an arm of type `t` takes from Python, "" for nothing.
std::string arm_kind(Dwarf_Die *t)
{
    Dwarf_Die pointee;
    Dwarf_Attribute attr;
    Dwarf_Word enc = 0;
    switch (dwarf_tag(t))
    {
    case DW_TAG_enumeration_type:
        return "int";
    case DW_TAG_base_type:
        if (dwarf_attr(t, DW_AT_encoding, &attr) == nullptr || dwarf_formudata(&attr, &enc) != 0
            || dwarf_bytesize(t) > 8)
            return "";
        if (enc == DW_ATE_boolean)
            return "bool";
        if (enc == DW_ATE_float)
            return "float";
        return enc == DW_ATE_signed || enc == DW_ATE_unsigned || enc == DW_ATE_signed_char
                || enc == DW_ATE_unsigned_char ? "int" : "";
    case DW_TAG_pointer_type:
        return pointed_function(t, &pointee) ? "callable" : "";
    case DW_TAG_structure_type:
    {
        std::vector<Dwarf_Die> members = children(t, DW_TAG_member);
        Dwarf_Die p, n;
        return members.size() == 2 && peeled_type(&members[0], &p) && peeled_type(&members[1], &n)
                && dwarf_tag(&p) == DW_TAG_pointer_type && peeled_type(&p, &pointee)
                && dwarf_tag(&pointee) == DW_TAG_base_type && dwarf_bytesize(&pointee) == 1
                && arm_kind(&pointee) == "int" && dwarf_tag(&n) == DW_TAG_base_type && arm_kind(&n) == "int"
            ? "bytes" : "";
    }
    default:
        return "";
    }
}

// Why the tagged struct `type` cannot be returned, "" if it can. `checking`
// holds the structs being checked: an arm may return the struct it is in.
std::string tagged_refusal(Dwarf_Die *type, std::set<Dwarf_Off> &checking, bool &closure)
{
    Dwarf_Die tag, arms_type;
    if (!tagged_parts(type, &tag, &arms_type) || !checking.insert(dwarf_dieoffset(type)).second)
        return "";
    if (const std::string field = bit_field(type); !field.empty())
        return "'" + field + "' is a bit-field";
    std::vector<Dwarf_Die> tags = children(&tag, DW_TAG_enumerator);
    std::vector<Dwarf_Die> arms = children(&arms_type, DW_TAG_member);
    if (tags.size() != arms.size() + 1 && tags.size() != arms.size() + 2)
        return "its tag has " + std::to_string(tags.size()) + " values for " + std::to_string(arms.size())
            + " arms; it needs " + std::to_string(arms.size() + 1) + " (error, then one per arm) or "
            + std::to_string(arms.size() + 2) + " (and no value)";
    for (std::size_t i = 0; i < tags.size(); ++i)
        if (enumerator_value(&tags[i]) != std::to_string(i))
            return "its tag's values must be 0, 1, 2, ... in order";

    std::vector<std::pair<std::string, std::string>> kinds; // kind, arm
    for (Dwarf_Die &arm : arms)
    {
        const std::string name = die_name(&arm);
        Dwarf_Die t, fn, ret, ret_tag, ret_arms;
        const std::string kind = peeled_type(&arm, &t) ? arm_kind(&t) : "";
        if (kind.empty())
            return "arm '" + name + "' of type '" + referenced_type(&arm) + "' takes no Python value";
        for (const auto &[other, other_name] : kinds)
            if (other == kind)
                return "arms '" + other_name + "' and '" + name + "' both take a Python " + kind;
        kinds.emplace_back(kind, name);
        if (kind != "callable")
            continue;

        closure = true;
        pointed_function(&t, &fn);
        std::vector<Dwarf_Die> params = children(&fn, DW_TAG_formal_parameter);
        if (!children(&fn, DW_TAG_unspecified_parameters).empty())
            return "arm '" + name + "' is variadic or has no prototype; no parameters is (void)";
        for (std::size_t i = 0; i < params.size(); ++i)
        {
            const std::string which = "parameter " + std::to_string(i + 1) + " of arm '" + name + "'";
            if (contains_union(&params[i]))
                return which + " has a union in it";
            Dwarf_Die p;
            if (peeled_type(&params[i], &p) && dwarf_tag(&p) == DW_TAG_structure_type && die_name(&p).empty())
                return which + " is an unnamed struct; give it a name";
        }
        const bool returns = peeled_type(&fn, &ret);
        const bool tagged = returns && tagged_parts(&ret, &ret_tag, &ret_arms);
        if (returns && dwarf_tag(&ret) == DW_TAG_structure_type && die_name(&ret).empty()
            && (!tagged || referenced_type(&fn) == "void"))
            return "arm '" + name + "' returns an unnamed struct; give it a name";
        if (tagged)
        {
            const std::string why = tagged_refusal(&ret, checking, closure);
            if (!why.empty())
                return "arm '" + name + "' returns '" + referenced_type(&fn) + "': " + why;
        }
        else if (contains_union(&fn))
            return "arm '" + name + "' returns '" + referenced_type(&fn) + "', which has a union in it";
        else if (returns && dwarf_tag(&ret) == DW_TAG_pointer_type)
            return "arm '" + name + "' returns a pointer, '" + referenced_type(&fn) + "'";
        if (params.empty()
            && !(tagged && children(&ret_tag, DW_TAG_enumerator).size()
                               == children(&ret_arms, DW_TAG_member).size() + 2))
            return "arm '" + name + "' takes no parameters, so it must return a tagged struct with a no-value tag";
    }
    Dwarf_Word size, align;
    if (!default_layout(type, size, align))
        return "its layout is not C's default one (is it packed or aligned?)";
    return "";
}

// Fill `entry`'s refusal and returns_* from its subprogram.
void check_unions(Dwarf_Die *die, FunLinkEntry &entry)
{
    static const char *const only = " has a union in it; a union can only be in a tagged struct that is returned";
    Dwarf_Die ret, tag, arms;
    if (peeled_type(die, &ret) && tagged_parts(&ret, &tag, &arms))
    {
        entry.returns_tagged = true;
        std::set<Dwarf_Off> checking;
        const std::string why = tagged_refusal(&ret, checking, entry.returns_closure);
        if (!why.empty())
            entry.refusal = "return type '" + entry.return_type + "': " + why;
    }
    else if (contains_union(die))
        entry.refusal = "return type '" + entry.return_type + "'" + only;
    std::vector<Dwarf_Die> params = children(die, DW_TAG_formal_parameter);
    for (std::size_t i = 0; entry.refusal.empty() && i < params.size(); ++i)
        if (contains_union(&params[i]))
            entry.refusal = "parameter '" + entry.params[i].second + "'" + only;
}

// Append the definition of `struct_die` (and any by-value struct it contains,
// emitted first so it is defined before use) to `out`, skipping names already
// in `seen`. `seen` is marked before recursing so a malformed cycle terminates.
// `spelled` is the type as the trampolines name it.
void collect_struct(Dwarf_Die *struct_die, const std::string &spelled, std::vector<StructDef> &out,
                    std::set<std::string> &seen)
{
    Dwarf_Die tag, arms;
    const bool tagged = tagged_parts(struct_die, &tag, &arms);
    const std::string n = tagged && dwarf_diename(struct_die) == nullptr ? spelled : die_name(struct_die);
    if (n.empty() || seen.count(n))
        return;
    seen.insert(n);

    StructDef def;
    def.name = n;
    std::vector<std::pair<Dwarf_Die, std::string>> nested;

    if (tagged)
    {
        for (Dwarf_Die &m : children(struct_die, DW_TAG_member))
            def.fields.push_back(declaration(&m, die_name(&m)));
        out.push_back(std::move(def));
        for (Dwarf_Die &arm : children(&arms, DW_TAG_member))
        {
            Dwarf_Die t, fn, s;
            if (!peeled_type(&arm, &t) || !pointed_function(&t, &fn))
                continue;
            if (struct_type_of(&fn, &s))
                collect_struct(&s, referenced_type(&fn), out, seen);
            for (Dwarf_Die &p : children(&fn, DW_TAG_formal_parameter))
                if (struct_type_of(&p, &s))
                    collect_struct(&s, referenced_type(&p), out, seen);
        }
        return;
    }

    Dwarf_Die member;
    if (dwarf_child(struct_die, &member) == 0)
    {
        do
        {
            if (dwarf_tag(&member) != DW_TAG_member)
                continue;
            const char *mname = dwarf_diename(&member);
            std::string mtype, mdims;
            member_type_and_dims(&member, mtype, mdims);
            def.fields.emplace_back(mtype, std::string(mname ? mname : "") + mdims);
            Dwarf_Die ms;
            if (struct_type_of(&member, &ms))
                nested.emplace_back(ms, referenced_type(&member));
        } while (dwarf_siblingof(&member, &member) == 0);
    }

    for (auto &[ms, name] : nested)
        collect_struct(&ms, name, out, seen); // dependencies before the dependent
    out.push_back(std::move(def));
}

FunLinkEntry entry_from_subprogram(Dwarf_Die *die, const char *decl_file)
{
    const char *fname = dwarf_diename(die);
    std::string module = module_from_decl_file(decl_file);
    std::string return_type = referenced_type(die);

    std::vector<std::pair<std::string, std::string>> params;
    Dwarf_Die child;
    if (dwarf_child(die, &child) == 0)
    {
        do
        {
            if (dwarf_tag(&child) != DW_TAG_formal_parameter)
                continue;
            std::string type = referenced_type(&child);
            // GCC keeps parameter names with -g, but they're only used to name
            // locals inside the generated trampoline, so synthesise a unique
            // identifier when one is missing rather than failing.
            const char *pname = dwarf_diename(&child);
            std::string name = pname ? pname : ("arg" + std::to_string(params.size()));
            params.emplace_back(std::move(type), std::move(name));
        } while (dwarf_siblingof(&child, &child) == 0);
    }

    FunLinkEntry entry(module, fname ? fname : "", return_type, params);
    entry.lang = lang_from_decl_file(decl_file);
    entry.decl_file = decl_file;
    dwarf_decl_line(die, &entry.decl_line);
    check_unions(die, entry);
    return entry;
}

} // namespace

std::vector<FunLinkEntry> load_dwarf_map(const std::string &path)
{
    std::vector<FunLinkEntry> linkmap;

    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0)
    {
#ifdef DEBUG
        std::cerr << "load_dwarf_map: cannot open " << path << std::endl;
#endif
        return linkmap;
    }

    Dwarf *dbg = dwarf_begin(fd, DWARF_C_READ);
    if (dbg == nullptr)
    {
#ifdef DEBUG
        std::cerr << "load_dwarf_map: no DWARF in " << path << std::endl;
#endif
        close(fd);
        return linkmap;
    }

    Dwarf_Off off = 0;
    Dwarf_Off next_off = 0;
    size_t header_size = 0;
    while (dwarf_nextcu(dbg, off, &next_off, &header_size,
                        nullptr, nullptr, nullptr) == 0)
    {
        Dwarf_Die cu;
        if (dwarf_offdie(dbg, off + header_size, &cu) != nullptr)
        {
            Dwarf_Die child;
            if (dwarf_child(&cu, &child) == 0)
            {
                do
                {
                    if (dwarf_tag(&child) != DW_TAG_subprogram)
                        continue;
                    // Only defined, externally-visible stub functions: a
                    // definition carries DW_AT_low_pc (a bare declaration does
                    // not), and the decl-file marks it as one of ours.
                    if (dwarf_diename(&child) == nullptr)
                        continue;
                    if (!dwarf_hasattr(&child, DW_AT_low_pc))
                        continue;
                    const char *decl_file = dwarf_decl_file(&child);
                    if (!is_stub_decl_file(decl_file))
                        continue;
                    // linkpy.h's, not a Python function.
                    if (die_name(&child) == "linkpy_release")
                        continue;
                    linkmap.push_back(entry_from_subprogram(&child, decl_file));
                } while (dwarf_siblingof(&child, &child) == 0);
            }
        }
        off = next_off;
    }

    dwarf_end(dbg);
    close(fd);
    return linkmap;
}

std::vector<StructDef> load_dwarf_structs(const std::string &path)
{
    std::vector<StructDef> structs;
    std::set<std::string> seen;

    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0)
        return structs;

    Dwarf *dbg = dwarf_begin(fd, DWARF_C_READ);
    if (dbg == nullptr)
    {
        close(fd);
        return structs;
    }

    Dwarf_Off off = 0;
    Dwarf_Off next_off = 0;
    size_t header_size = 0;
    while (dwarf_nextcu(dbg, off, &next_off, &header_size,
                        nullptr, nullptr, nullptr) == 0)
    {
        Dwarf_Die cu;
        if (dwarf_offdie(dbg, off + header_size, &cu) != nullptr)
        {
            Dwarf_Die child;
            if (dwarf_child(&cu, &child) == 0)
            {
                do
                {
                    // Mirror load_dwarf_map's filter: defined stub functions only.
                    if (dwarf_tag(&child) != DW_TAG_subprogram)
                        continue;
                    if (dwarf_diename(&child) == nullptr)
                        continue;
                    if (!dwarf_hasattr(&child, DW_AT_low_pc))
                        continue;
                    if (!is_stub_decl_file(dwarf_decl_file(&child)))
                        continue;

                    // Return type, then each parameter: collect any by-value struct.
                    Dwarf_Die s;
                    if (struct_type_of(&child, &s))
                        collect_struct(&s, referenced_type(&child), structs, seen);

                    Dwarf_Die param;
                    if (dwarf_child(&child, &param) == 0)
                    {
                        do
                        {
                            if (dwarf_tag(&param) != DW_TAG_formal_parameter)
                                continue;
                            Dwarf_Die ps;
                            if (struct_type_of(&param, &ps))
                                collect_struct(&ps, referenced_type(&param), structs, seen);
                        } while (dwarf_siblingof(&param, &param) == 0);
                    }
                } while (dwarf_siblingof(&child, &child) == 0);
            }
        }
        off = next_off;
    }

    dwarf_end(dbg);
    close(fd);
    return structs;
}

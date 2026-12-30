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
bool named_type(Dwarf_Die *owner, const std::string &name);
bool peeled_type(Dwarf_Die *owner, Dwarf_Die *out);
bool points_to_const(Dwarf_Die *pointer);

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
    {
        // A struct's const may be in a typedef, which its name leaves out.
        const std::string to = referenced_type(die);
        Dwarf_Die t;
        const bool lost = to.starts_with("struct ") && peeled_type(die, &t) && points_to_const(die);
        return (lost ? "const " : "") + to + " *";
    }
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
// the marker, so "mytest.py.c"/"mytest.py.h" and "mytest.lua.c"/"mytest.lua.h"
// all map to "mytest".
std::string module_from_decl_file(const char *decl_file)
{
    const std::string base = std::filesystem::path(decl_file).filename().string();
    return base.substr(0, std::min(base.rfind(".py."), base.rfind(".lua.")));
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
bool peeled_type(Dwarf_Die *owner, Dwarf_Die *out);
std::string cxx_type(Dwarf_Die *owner);
static void member_type_and_dims(Dwarf_Die *member, std::string &type, std::string &dims)
{
    dims.clear();
    Dwarf_Attribute attr;
    Dwarf_Die t;
    if (!peeled_type(member, &t) || dwarf_tag(&t) != DW_TAG_array_type)
    {
        type = referenced_type(member);
        return;
    }
    Dwarf_Die element;
    type = peeled_type(&t, &element) && dwarf_tag(&element) == DW_TAG_base_type ? cxx_type(&t) : referenced_type(&t);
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
    if (named_type(owner, "linkpy_object"))
        return "struct linkpy_object *";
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

// Whether `owner`'s type is the typedef `name`, or that with qualifiers or further typedefs.
bool named_type(Dwarf_Die *owner, const std::string &name)
{
    Dwarf_Attribute attr;
    Dwarf_Die t = *owner;
    while (dwarf_attr(&t, DW_AT_type, &attr) != nullptr && dwarf_formref_die(&attr, &t) != nullptr)
    {
        const int tag = dwarf_tag(&t);
        if (tag == DW_TAG_typedef && die_name(&t) == name)
            return true;
        if (tag != DW_TAG_typedef && tag != DW_TAG_const_type && tag != DW_TAG_volatile_type)
            break;
    }
    return false;
}

// Whether a pointer type is to text of linkpy.h's.
bool typed_text(Dwarf_Die *pointer) { return named_type(pointer, "linkpy_latin1") || named_type(pointer, "linkpy_utf8"); }

// Whether `at` + 1 in `owners`, members or parameters, is the length of the pointer at `at`.
bool has_len(std::vector<Dwarf_Die> &owners, std::size_t at)
{
    return at + 1 < owners.size() && named_type(&owners[at + 1], "linkpy_len");
}

const char *const LONE_LEN = "a linkpy_len has to follow a pointer to its data";

// Whether a pointer type points to something with that qualifier.
bool points_to_qualified(Dwarf_Die *pointer, int qualifier)
{
    Dwarf_Attribute attr;
    Dwarf_Die t = *pointer;
    while (dwarf_attr(&t, DW_AT_type, &attr) != nullptr && dwarf_formref_die(&attr, &t) != nullptr)
    {
        const int tag = dwarf_tag(&t);
        if (tag == qualifier)
            return true;
        if (tag != DW_TAG_typedef && tag != DW_TAG_const_type && tag != DW_TAG_volatile_type)
            break;
    }
    return false;
}

bool points_to_const(Dwarf_Die *pointer) { return points_to_qualified(pointer, DW_TAG_const_type); }

// The declaration of `name` with `owner`'s type, as (all before the name, the
// name and all after it). Enums, unions and structs are written out in place.
// `tag`: an enum with its values, which only a tagged struct's needs.
std::pair<std::string, std::string> declaration(Dwarf_Die *owner, const std::string &name, bool tag = false);
bool lendable(Dwarf_Die *owner);
bool tagged_parts(Dwarf_Die *type, Dwarf_Die *tag, Dwarf_Die *arms);

// The declaration of `name` with the type `owner` has in a plain struct or in a
// C function passed to Python: unqualified, and without typedefs, except for
// what the marshaller tells apart by one.
std::pair<std::string, std::string> plain_declaration(Dwarf_Die *owner, const std::string &name)
{
    Dwarf_Die t, fn, pointee;
    if (named_type(owner, "linkpy_object"))
        return {"struct linkpy_object *", name};
    if (named_type(owner, "linkpy_dict_len"))
        return {"linkpy::py::dict_len", name};
    if (named_type(owner, "linkpy_len"))
        return {"linkpy::py::data_len", name};
    if (named_type(owner, "linkpy_self"))
        return {"linkpy::py::held_self", name};
    if (!peeled_type(owner, &t))
        return {"void", name};
    switch (dwarf_tag(&t))
    {
    case DW_TAG_enumeration_type:
        // One in a struct stays an enum, not to be taken for a length.
        return name.empty() ? std::pair{cxx_type(owner), name} : declaration(owner, name);
    case DW_TAG_base_type:
        return {cxx_type(owner), name};
    case DW_TAG_pointer_type:
        if (!peeled_type(&t, &pointee))
            return {"void *", name};
        if (dwarf_tag(&pointee) == DW_TAG_base_type)
            return {(points_to_const(&t) ? "const " : "")
                    + (named_type(&t, "linkpy_latin1") ? "linkpy::py::latin1" : named_type(&t, "linkpy_utf8") ? "linkpy::py::utf8" : cxx_type(&t)) + " *", name};
        if (pointed_function(&t, &fn))
        {
            std::string params;
            for (Dwarf_Die &p : children(&fn, DW_TAG_formal_parameter))
                params += (params.empty() ? "" : ", ") + plain_declaration(&p, "").first;
            const auto [before, after] = plain_declaration(&fn, "");
            return {before + " (*", name + ")(" + params + ")" + after};
        }
        return {type_name(&t), name};
    case DW_TAG_array_type:
    {
        std::string type, dims;
        member_type_and_dims(owner, type, dims);
        return {type, name + dims};
    }
    case DW_TAG_structure_type:
        // An unnamed one is written out where it is, if it is a member.
        if (die_name(&t).empty())
            return name.empty() ? std::pair{referenced_type(owner), name} : declaration(owner, name);
        [[fallthrough]];
    default:
        return {type_name(&t), name};
    }
}

std::pair<std::string, std::string> declaration(Dwarf_Die *owner, const std::string &name, bool tag)
{
    Dwarf_Die t, fn;
    if (!peeled_type(owner, &t))
        return {"void", name};
    std::string text;
    int count = 0;
    std::vector<Dwarf_Die> params;
    switch (dwarf_tag(&t))
    {
    case DW_TAG_enumeration_type:
        // Not under their own names, which C++ or Python.h may use.
        for (Dwarf_Die &e : tag ? children(&t, DW_TAG_enumerator) : std::vector<Dwarf_Die>())
            text += (text.empty() ? "" : ", ") + ("e" + std::to_string(count++)) + " = " + enumerator_value(&e);
        return {"enum : " + cxx_type(owner) + " { " + text + " }", name};
    case DW_TAG_structure_type:
        if (!die_name(&t).empty())
            return {type_name(&t), name};
        [[fallthrough]];
    case DW_TAG_union_type:
        for (Dwarf_Die &m : children(&t, DW_TAG_member))
        {
            Dwarf_Die e, arms;
            const auto [before, after] = declaration(&m, die_name(&m), count++ == 0 && tagged_parts(&t, &e, &arms));
            text += before + (before.ends_with("(*") ? "" : " ") + after + "; ";
        }
        return {(dwarf_tag(&t) == DW_TAG_union_type ? "union { " : "struct { ") + text + "}", name};
    case DW_TAG_pointer_type:
        if (!pointed_function(&t, &fn))
            return plain_declaration(owner, name);
        params = children(&fn, DW_TAG_formal_parameter);
        for (std::size_t i = 0; i < params.size(); ++i)
            text += (text.empty() ? "" : ", ")
                + (has_len(params, i) || named_type(&params[i], "linkpy_len") || lendable(&params[i])
                       ? plain_declaration(&params[i], "").first : cxx_type(&params[i]));
        return {cxx_type(&fn) + " (*", name + ")(" + (text.empty() ? "void" : text) + ")"};
    default:
        return plain_declaration(owner, name);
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

std::string arm_kind(Dwarf_Die *t);

// Whether a value of `owner`'s type has a function pointer in it, not following pointers.
bool contains_function(Dwarf_Die *owner)
{
    Dwarf_Die t, fn;
    if (!peeled_type(owner, &t))
        return false;
    if (dwarf_tag(&t) == DW_TAG_array_type)
        return contains_function(&t);
    return pointed_function(&t, &fn)
        || (dwarf_tag(&t) == DW_TAG_structure_type
            && std::ranges::any_of(children(&t, DW_TAG_member), [](Dwarf_Die m) { return contains_function(&m); }));
}

// Whether a value of `owner`'s type has one of linkpy.h's types in it.
bool contains_linkpy_type(Dwarf_Die *owner)
{
    Dwarf_Die t;
    if (named_type(owner, "linkpy_object") || named_type(owner, "linkpy_dict_len") || named_type(owner, "linkpy_len"))
        return true;
    if (!peeled_type(owner, &t))
        return false;
    if (dwarf_tag(&t) == DW_TAG_pointer_type)
        return typed_text(&t);
    if (dwarf_tag(&t) == DW_TAG_array_type)
        return contains_linkpy_type(&t);
    return dwarf_tag(&t) == DW_TAG_structure_type
        && std::ranges::any_of(children(&t, DW_TAG_member), [](Dwarf_Die m) { return contains_linkpy_type(&m); });
}

bool void_pointer(Dwarf_Die *owner)
{
    Dwarf_Die t, pointee;
    return peeled_type(owner, &t) && dwarf_tag(&t) == DW_TAG_pointer_type && !peeled_type(&t, &pointee);
}

// The members of a struct of just functions and then the void *self they take, without that; else none.
std::vector<Dwarf_Die> functions_of(Dwarf_Die *type)
{
    std::vector<Dwarf_Die> members;
    if (dwarf_tag(type) == DW_TAG_structure_type)
        members = children(type, DW_TAG_member);
    if (members.size() < 2 || !void_pointer(&members.back()))
        return {};
    members.pop_back();
    for (Dwarf_Die &m : members)
        if (Dwarf_Die t, fn; !peeled_type(&m, &t) || !pointed_function(&t, &fn))
            return {};
    return members;
}

// The struct a struct of a pointer to structs and an integer is an array of.
bool array_item(Dwarf_Die *type, Dwarf_Die *item)
{
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    Dwarf_Die items, len;
    return dwarf_tag(type) == DW_TAG_structure_type && members.size() == 2
        && !named_type(&members[0], "linkpy_object") && peeled_type(&members[0], &items)
        && dwarf_tag(&items) == DW_TAG_pointer_type && peeled_type(&items, item)
        && dwarf_tag(item) == DW_TAG_structure_type && peeled_type(&members[1], &len)
        && dwarf_tag(&len) == DW_TAG_base_type && arm_kind(&len) == "int";
}

// Whether a struct is text or bytes for Python: a pointer to linkpy_latin1, linkpy_utf8 or unsigned char and an integer.
bool counted_bytes(Dwarf_Die *type)
{
    if (dwarf_tag(type) != DW_TAG_structure_type || arm_kind(type) != "bytes")
        return false;
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    Dwarf_Die data, pointee;
    return !named_type(&members[1], "linkpy_dict_len") && peeled_type(&members[0], &data) && peeled_type(&data, &pointee)
        && (typed_text(&data) || die_name(&pointee) == "unsigned char");
}

// Whether a struct is a tuple: its members are _0, _1, ... in order.
bool is_tuple(Dwarf_Die *type)
{
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    std::size_t i = 0;
    return dwarf_tag(type) == DW_TAG_structure_type && !members.empty()
        && std::ranges::all_of(members, [&](Dwarf_Die m) { return die_name(&m) == "_" + std::to_string(i++); });
}

// Whether a parameter needs more than struct and string conversion, and so to_python's check.
bool new_value(Dwarf_Die *owner)
{
    Dwarf_Die t, item;
    if (contains_union(owner) || contains_function(owner) || contains_linkpy_type(owner))
        return true;
    if (!peeled_type(owner, &t) || dwarf_tag(&t) != DW_TAG_structure_type)
        return false;
    return is_tuple(&t) || counted_bytes(&t) || array_item(&t, &item)
        || std::ranges::any_of(children(&t, DW_TAG_member), [](Dwarf_Die m) { return new_value(&m); });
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
    if (Dwarf_Die element; tag == DW_TAG_array_type)
        return peeled_type(type, &element) && default_layout(&element, size, align)
            && dwarf_aggregate_size(type, &size) == 0;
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

// Why the tag does not match the arms, "" if it does.
std::string tag_refusal(Dwarf_Die &tag, Dwarf_Die &arms_type)
{
    std::vector<Dwarf_Die> tags = children(&tag, DW_TAG_enumerator);
    std::vector<Dwarf_Die> arms = children(&arms_type, DW_TAG_member);
    if (tags.size() != arms.size() + 1 && tags.size() != arms.size() + 2)
        return "its tag has " + std::to_string(tags.size()) + " values for " + std::to_string(arms.size())
            + " arms; it needs " + std::to_string(arms.size() + 1) + " (error, then one per arm) or "
            + std::to_string(arms.size() + 2) + " (and no value)";
    for (std::size_t i = 0; i < tags.size(); ++i)
        if (enumerator_value(&tags[i]) != std::to_string(i))
            return "its tag's values must be 0, 1, 2, ... in order";
    return "";
}

std::string value_refusal(Dwarf_Die *owner, FunLinkEntry &entry);
std::string function_refusal(Dwarf_Die *fn, const std::string &arm, std::set<Dwarf_Off> &checking, FunLinkEntry &entry);
std::string lent_refusal(Dwarf_Die *owner, bool with_len, FunLinkEntry &entry);
bool points_to_struct(Dwarf_Die *owner);
std::string tagged_refusal(Dwarf_Die *type, std::set<Dwarf_Off> &checking, FunLinkEntry &entry);

// What is wrong with a type of a value between C and Python, and in which member.
struct Problem
{
    std::string what;
    std::string member;
    explicit operator bool() const { return !what.empty(); }
    Problem in(Dwarf_Die *outer) const { return {what, die_name(outer) + (member.empty() ? "" : "." + member)}; }
    std::string text() const { return what + (member.empty() ? "" : " (member '" + member + "')"); }
};

bool cxx_keyword(const std::string &name)
{
    static const std::set<std::string> words = {
        "alignas", "alignof", "and", "and_eq", "asm", "bitand", "bitor", "bool", "catch", "char8_t", "char16_t", "char32_t", "class",
        "compl", "concept", "const_cast", "consteval", "constexpr", "constinit", "co_await", "co_return", "co_yield", "decltype",
        "delete", "dynamic_cast", "explicit", "export", "false", "friend", "mutable", "namespace", "new", "noexcept", "not", "not_eq",
        "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "reinterpret_cast", "requires", "static_assert",
        "static_cast", "template", "this", "thread_local", "throw", "true", "try", "typeid", "typename", "using", "virtual",
        "wchar_t", "xor", "xor_eq"};
    return words.contains(name);
}

Problem layout_problem(Dwarf_Die *type)
{
    Dwarf_Word size, align;
    if (const std::string field = bit_field(type); !field.empty())
        return {"'" + field + "' is a bit-field", ""};
    for (Dwarf_Die &m : children(type, DW_TAG_member))
        if (cxx_keyword(die_name(&m)))
            return {"'" + die_name(&m) + "' is a keyword of C++", ""};
    if (!default_layout(type, size, align))
        return {"its layout is not C's default one (is it packed or aligned?)", ""};
    return {};
}

// Why PyObject_to_T cannot make a result of `owner`'s type, and in which member.
Problem result_problem(Dwarf_Die *owner)
{
    const Problem none{"takes no Python value", ""};
    Dwarf_Die t, element;
    if (!peeled_type(owner, &t))
        return none;
    if (dwarf_tag(&t) == DW_TAG_array_type)
        return peeled_type(&t, &element) && dwarf_tag(&element) == DW_TAG_base_type && dwarf_bytesize(&element) == 1
                && arm_kind(&element) == "int" && children(&t, DW_TAG_subrange_type).size() == 1 ? Problem{} : none;
    if (dwarf_tag(&t) != DW_TAG_structure_type)
        return dwarf_tag(&t) != DW_TAG_pointer_type && !arm_kind(&t).empty() ? Problem{} : none;
    if (const Problem p = layout_problem(&t))
        return p;
    for (Dwarf_Die &m : children(&t, DW_TAG_member))
        if (const Problem p = result_problem(&m))
            return p.in(&m);
    return {};
}

// Whether all members of a struct are function pointers: the methods of a Python object.
bool is_method_struct(Dwarf_Die *type)
{
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    return dwarf_tag(type) == DW_TAG_structure_type && !members.empty() && !die_name(type).empty()
        && std::ranges::all_of(members, [](Dwarf_Die m) {
               Dwarf_Die t, fn;
               return peeled_type(&m, &t) && pointed_function(&t, &fn);
           });
}

// Why C cannot call the functions of the struct of methods `type`, "" if it can.
std::string methods_refusal(Dwarf_Die *type, std::set<Dwarf_Off> &checking, FunLinkEntry &entry)
{
    if (!checking.insert(dwarf_dieoffset(type)).second)
        return "";
    if (cxx_keyword(die_name(type)))
        return "tag '" + die_name(type) + "' is a keyword in C++";
    for (Dwarf_Die &m : children(type, DW_TAG_member))
    {
        Dwarf_Die t, fn;
        if (!peeled_type(&m, &t) || !pointed_function(&t, &fn))
            continue;
        if (const std::string why = function_refusal(&fn, "", checking, entry); !why.empty())
            return "method '" + die_name(&m) + "' " + why;
    }
    return "";
}

// Why Python cannot give C a declared struct, "" if it can.
std::string struct_refusal(Dwarf_Die *type)
{
    std::set<Dwarf_Off> checking;
    FunLinkEntry needs("", "", "", {});
    if (cxx_keyword(die_name(type)))
        return "'" + die_name(type) + "' is a keyword in C++";
    if (is_method_struct(type))
        return methods_refusal(type, checking, needs);
    for (Dwarf_Die &m : children(type, DW_TAG_member))
    {
        Dwarf_Die t, fn;
        if (!peeled_type(&m, &t) || !pointed_function(&t, &fn))
            return "is no struct of methods: '" + die_name(&m) + "' is no function pointer";
    }
    return std::string("is no struct of methods: it ") + (dwarf_hasattr(type, DW_AT_declaration) ? "is not defined"
        : children(type, DW_TAG_member).empty() ? "is empty" : "has no name");
}

// Why C cannot call a Python function through a pointer to the function type
// `fn`, "" if it can. `arm`: the arm the pointer is, "" for a type of linkpy_cast's.
std::string function_refusal(Dwarf_Die *fn, const std::string &arm, std::set<Dwarf_Off> &checking, FunLinkEntry &entry)
{
    const bool cast = arm.empty();
    const std::string prefix = cast ? "" : arm + " ";
    std::vector<Dwarf_Die> params = children(fn, DW_TAG_formal_parameter);
    if (!children(fn, DW_TAG_unspecified_parameters).empty())
        return prefix + "is variadic or has no prototype; no parameters is (void)";
    for (std::size_t i = 0; i < params.size(); ++i)
    {
        const std::string which = "parameter " + std::to_string(i + 1) + (cast ? "" : " of " + arm);
        const bool with_len = has_len(params, i);
        if (with_len || (points_to_struct(&params[i]) && (cast || lendable(&params[i]))))
        {
            if (const std::string why = lent_refusal(&params[i], with_len, entry); !why.empty())
                return which + ": " + why;
            i += with_len;
            continue;
        }
        if (cast || new_value(&params[i]))
        {
            if (const std::string why = value_refusal(&params[i], entry); !why.empty())
                return which + ": " + why;
            continue;
        }
        Dwarf_Die p;
        if (peeled_type(&params[i], &p) && dwarf_tag(&p) == DW_TAG_structure_type && die_name(&p).empty())
            return which + " is an unnamed struct; give it a name";
    }
    Dwarf_Die ret, tag, arms;
    if (!peeled_type(fn, &ret) || (cast && named_type(fn, "linkpy_object")))
        return "";
    const bool tagged = tagged_parts(&ret, &tag, &arms);
    const std::string returns = prefix + "returns '" + referenced_type(fn) + "'";
    if (Dwarf_Die returned; cast && pointed_function(&ret, &returned))
    {
        const std::string why = function_refusal(&returned, "", checking, entry);
        return why.empty() ? "" : "returns a function that " + why;
    }
    if (Dwarf_Die pointee; cast && dwarf_tag(&ret) == DW_TAG_pointer_type && peeled_type(&ret, &pointee) && is_method_struct(&pointee))
    {
        const std::string why = methods_refusal(&pointee, checking, entry);
        return why.empty() ? "" : "returns a struct whose " + why;
    }
    if (dwarf_tag(&ret) == DW_TAG_structure_type && die_name(&ret).empty() && (!tagged || referenced_type(fn) == "void"))
        return prefix + "returns an unnamed struct; give it a name";
    if (tagged)
    {
        const std::string why = tagged_refusal(&ret, checking, entry);
        return why.empty() ? "" : returns + ": " + why;
    }
    if (contains_union(fn))
        return returns + ", which has a union in it";
    if (dwarf_tag(&ret) == DW_TAG_pointer_type)
        return prefix + "returns a pointer, '" + referenced_type(fn) + "'";
    if (contains_function(fn))
        return returns + ", which has a function in it";
    if (contains_linkpy_type(fn))
        return returns + ", which has a type of linkpy.h in it";
    const Problem p = result_problem(fn);
    return p ? returns + ": " + p.text() : "";
}

// Whether `type` is a struct of a pointer to `text`, one of linkpy.h's, and a length.
bool text_struct(Dwarf_Die *type, const char *text)
{
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    Dwarf_Die data;
    return members.size() == 2 && peeled_type(&members[0], &data) && named_type(&data, text);
}

// Why the tagged struct `type` cannot be returned, "" if it can. `checking`
// holds the structs being checked: an arm may return the struct it is in.
std::string tagged_refusal(Dwarf_Die *type, std::set<Dwarf_Off> &checking, FunLinkEntry &entry)
{
    Dwarf_Die tag, arms_type;
    if (!tagged_parts(type, &tag, &arms_type) || !checking.insert(dwarf_dieoffset(type)).second)
        return "";
    if (const std::string field = bit_field(type); !field.empty())
        return "'" + field + "' is a bit-field";
    if (const std::string why = tag_refusal(tag, arms_type); !why.empty())
        return why;
    std::vector<Dwarf_Die> arms = children(&arms_type, DW_TAG_member);

    std::vector<std::pair<std::string, std::string>> kinds; // kind, arm; an arm of Latin-1 has two
    for (Dwarf_Die &arm : arms)
    {
        const std::string name = die_name(&arm);
        Dwarf_Die t, fn, ret, ret_tag, ret_arms;
        const std::string takes = peeled_type(&arm, &t) ? arm_kind(&t) : "";
        const std::string kind = takes == "bytes" && text_struct(&t, "linkpy_utf8") ? "str" : takes;
        if (kind.empty())
            return "arm '" + name + "' of type '" + referenced_type(&arm) + "' takes no Python value";
        for (const auto &[other, other_name] : kinds)
            if (other == kind)
                return "arms '" + other_name + "' and '" + name + "' both take a Python " + kind;
        kinds.emplace_back(kind, name);
        if (kind == "bytes" && text_struct(&t, "linkpy_latin1"))
            kinds.emplace_back("str", name);
        if (kind != "callable")
            continue;

        entry.returns_closure = true;
        pointed_function(&t, &fn);
        if (const std::string why = function_refusal(&fn, "arm '" + name + "'", checking, entry); !why.empty())
            return why;
        const bool tagged = peeled_type(&fn, &ret) && tagged_parts(&ret, &ret_tag, &ret_arms);
        if (children(&fn, DW_TAG_formal_parameter).empty()
            && !(tagged && children(&ret_tag, DW_TAG_enumerator).size()
                               == children(&ret_arms, DW_TAG_member).size() + 2))
            return "arm '" + name + "' takes no parameters, so it must return a tagged struct with a no-value tag";
    }
    Dwarf_Word size, align;
    if (!default_layout(type, size, align))
        return "its layout is not C's default one (is it packed or aligned?)";
    return "";
}

Problem from_python(Dwarf_Die *owner, std::set<Dwarf_Off> &seen);
Problem struct_from_python(Dwarf_Die *type, std::set<Dwarf_Off> &seen);
Problem lent_problem(Dwarf_Die *type);
bool optional_number(Dwarf_Die *owner);
bool points_to_struct(Dwarf_Die *owner);

// Why a member of a struct from Python cannot be a pointer to const that may be NULL.
Problem optional_from_python(Dwarf_Die *owner, std::set<Dwarf_Off> &seen)
{
    Dwarf_Die t, pointee;
    if (optional_number(owner))
        return {};
    if (!points_to_struct(owner) || !peeled_type(owner, &t) || !points_to_const(&t) || !peeled_type(&t, &pointee)
        || dwarf_hasattr(&pointee, DW_AT_declaration))
        return from_python(owner, seen);
    const Problem p = lent_problem(&pointee);
    return p ? p : struct_from_python(&pointee, seen);
}

// What the pointer `owner` that a linkpy_len follows has for Python: "bytes", "structs",
// whose type is then `item`, or "" for nothing.
std::string counted_kind(Dwarf_Die *owner, Dwarf_Die *item)
{
    Dwarf_Die t;
    if (named_type(owner, "linkpy_object") || !peeled_type(owner, &t) || dwarf_tag(&t) != DW_TAG_pointer_type
        || !peeled_type(&t, item))
        return "";
    if (dwarf_tag(item) == DW_TAG_structure_type)
        return "structs";
    return dwarf_tag(item) == DW_TAG_base_type && dwarf_bytesize(item) == 1 && arm_kind(item) == "int" ? "bytes" : "";
}

// Why a Python value cannot become a pointer and its linkpy_len.
Problem counted_from_python(Dwarf_Die *owner, std::set<Dwarf_Off> &seen)
{
    Dwarf_Die t, item;
    const std::string kind = counted_kind(owner, &item);
    if (kind.empty())
        return {LONE_LEN, ""};
    if (kind == "structs")
        return struct_from_python(&item, seen);
    return peeled_type(owner, &t) && points_to_const(&t) ? Problem{} : Problem{"takes no Python value", ""};
}

// Why a Python value cannot become the struct `type`. `seen` holds the structs
// checked: an array's items may be of the struct it is in.
Problem struct_from_python(Dwarf_Die *type, std::set<Dwarf_Off> &seen)
{
    const Problem none{"takes no Python value", ""};
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    if (die_name(type).empty() || members.empty())
        return none;
    if (!seen.insert(dwarf_dieoffset(type)).second)
        return {};
    if (const Problem p = layout_problem(type))
        return p;
    Dwarf_Die t;
    if (arm_kind(type) == "bytes" && peeled_type(&members[0], &t) && points_to_const(&t))
        return {};
    if (array_item(type, &t))
    {
        if (named_type(&members[1], "linkpy_dict_len"))
            return none.in(&members[1]);
        const Problem p = struct_from_python(&t, seen);
        return p ? p.in(&members[0]) : p;
    }
    for (std::size_t i = 0; i < members.size(); ++i)
    {
        const bool counted = has_len(members, i);
        if (const Problem p = counted ? counted_from_python(&members[i], seen) : optional_from_python(&members[i], seen))
            return p.in(&members[p.what == LONE_LEN && counted ? i + 1 : i]);
        i += counted;
    }
    return {};
}

Problem from_python(Dwarf_Die *owner, std::set<Dwarf_Off> &seen)
{
    const Problem none{"takes no Python value", ""};
    Dwarf_Die t, pointee;
    if (named_type(owner, "linkpy_object"))
        return {};
    if (named_type(owner, "linkpy_len"))
        return {LONE_LEN, ""};
    if (named_type(owner, "linkpy_dict_len") || !peeled_type(owner, &t))
        return none;
    switch (dwarf_tag(&t))
    {
    case DW_TAG_base_type:
    case DW_TAG_enumeration_type:
        return arm_kind(&t).empty() ? none : Problem{};
    case DW_TAG_pointer_type:
        return peeled_type(&t, &pointee) && die_name(&pointee) == "char" && points_to_const(&t)
                && !typed_text(&t) ? Problem{} : none;
    case DW_TAG_structure_type:
        return struct_from_python(&t, seen);
    default:
        return none;
    }
}

// A pointer to a const number, which Python may leave out.
bool optional_number(Dwarf_Die *owner)
{
    Dwarf_Die t, pointee;
    return peeled_type(owner, &t) && dwarf_tag(&t) == DW_TAG_pointer_type && points_to_const(&t) && peeled_type(&t, &pointee)
        && dwarf_tag(&pointee) == DW_TAG_base_type && !arm_kind(&pointee).empty()
        && (dwarf_bytesize(&pointee) > 1 || arm_kind(&pointee) == "bool");
}

// A pointer to bytes that are not const.
bool block_of_bytes(Dwarf_Die *owner)
{
    Dwarf_Die t, pointee;
    return !named_type(owner, "linkpy_object") && peeled_type(owner, &t) && dwarf_tag(&t) == DW_TAG_pointer_type
        && !points_to_const(&t) && peeled_type(&t, &pointee) && die_name(&pointee) == "unsigned char";
}

const Problem UNNAMED{"is an unnamed struct; give it a name", ""};

// Why the linkstub's struct of that name, and so a proxy, would not be C's.
Problem lent_problem(Dwarf_Die *type)
{
    const char *file = dwarf_decl_file(type);
    const std::string from = file != nullptr ? file : "";
    if (!die_name(type).starts_with("linkpy_") && (from.starts_with("/usr/include/") || from.starts_with("/usr/lib/")))
        return {"'" + type_name(type) + "' is defined by a system header", ""};
    for (Dwarf_Die &m : children(type, DW_TAG_member))
    {
        Dwarf_Die t;
        Dwarf_Word size;
        if (die_name(&m).empty())
            return {"has a member without a name", ""};
        if (peeled_type(&m, &t) && (dwarf_aggregate_size(&t, &size) != 0 || size == 0))
            return {"'" + die_name(&m) + "' has no size", ""};
    }
    return {};
}

// Whether the types of a signature can become Python values.
struct ToPython
{
    // Copied; lent, in which pointers to structs are followed; or given away by a C
    // function, with blocks of bytes that are Python's then.
    enum How { COPIED, LENT, GIVEN } how = COPIED;
    std::set<std::pair<Dwarf_Off, How>> seen{};   // being checked, or checked: a function may return the struct it is in
    bool functions = false;

    Problem value(Dwarf_Die *owner);
    Problem counted(Dwarf_Die *owner);
    Problem structure(Dwarf_Die *type);
    Problem function(Dwarf_Die *member, const std::string &which);
};

Problem ToPython::value(Dwarf_Die *owner)
{
    const Problem none{"'" + referenced_type(owner) + "' cannot be passed to Python", ""};
    Dwarf_Die t, pointee;
    if (named_type(owner, "linkpy_object"))
        return {};
    if (named_type(owner, "linkpy_dict_len"))
        return {"linkpy_dict_len is only for the length of a dict", ""};
    if (named_type(owner, "linkpy_len"))
        return {LONE_LEN, ""};
    if (!peeled_type(owner, &t))
        return none;
    switch (dwarf_tag(&t))
    {
    case DW_TAG_base_type:
    case DW_TAG_enumeration_type:
        return arm_kind(&t).empty() ? none : Problem{};
    case DW_TAG_pointer_type:
        if (pointed_function(&t, &pointee))
            return {"is a function pointer; pass a struct of it and its void *self", ""};
        if (how == GIVEN && block_of_bytes(owner))
            return {};
        if (how == LENT && points_to_struct(owner))
        {
            if (points_to_qualified(&t, DW_TAG_volatile_type))
                return none;
            Dwarf_Die tag, arms;
            const bool named = !die_name(&pointee).empty()
                || (tagged_parts(&pointee, &tag, &arms) && !referenced_type(&t).ends_with("void"));
            return named ? value(&t) : UNNAMED;
        }
        return peeled_type(&t, &pointee) && die_name(&pointee) == "char" && !typed_text(&t)
            ? Problem{} : none;
    case DW_TAG_array_type:
        return peeled_type(&t, &pointee) && dwarf_tag(&pointee) == DW_TAG_base_type && dwarf_bytesize(&pointee) == 1
                && arm_kind(&pointee) == "int" && children(&t, DW_TAG_subrange_type).size() == 1 ? Problem{} : none;
    case DW_TAG_union_type:
        return {"a union outside a tagged struct cannot be passed to Python", ""};
    case DW_TAG_structure_type:
        return structure(&t);
    default:
        return none;
    }
}

// The same for a pointer that a linkpy_len follows.
Problem ToPython::counted(Dwarf_Die *owner)
{
    Dwarf_Die t, item;
    const std::string kind = counted_kind(owner, &item);
    if (kind == "structs")
        return die_name(&item).empty() ? Problem{"is an unnamed struct; give it a name", ""} : structure(&item);
    if (kind == "bytes" && peeled_type(owner, &t) && (typed_text(&t) || die_name(&item) == "unsigned char"))
        return {};
    if (kind == "bytes" && die_name(&item) == "char")
        return {"a char * with a linkpy_len has to be a linkpy_latin1 *, linkpy_utf8 * or unsigned char *", ""};
    return {LONE_LEN, ""};
}

Problem ToPython::structure(Dwarf_Die *type)
{
    if (dwarf_hasattr(type, DW_AT_declaration))
        return {"'" + type_name(type) + "' cannot be passed to Python", ""};
    if (!seen.insert({dwarf_dieoffset(type), how}).second)
        return {};
    if (const Problem p = layout_problem(type))
        return p;
    if (const Problem p = how == LENT ? lent_problem(type) : Problem{})
        return p;
    std::vector<Dwarf_Die> members = children(type, DW_TAG_member);
    const auto each_member = [&]() -> Problem {
        for (std::size_t i = 0; i < members.size(); ++i)
        {
            const bool with_len = !is_tuple(type) && has_len(members, i);
            if (const Problem p = with_len ? counted(&members[i]) : value(&members[i]))
                return p.in(&members[p.what == LONE_LEN && with_len ? i + 1 : i]);
            i += with_len;
        }
        return {};
    };
    if (is_tuple(type))
        return each_member();
    if (counted_bytes(type))
        return {};
    if (Dwarf_Die items, len; how == GIVEN && members.size() == 2 && peeled_type(&members[0], &items)
        && dwarf_tag(&items) == DW_TAG_pointer_type && !points_to_const(&items) && block_of_bytes(&items)
        && peeled_type(&members[1], &len) && arm_kind(&len) == "int" && !named_type(&members[1], "linkpy_dict_len"))
        return {};

    if (Dwarf_Die item; array_item(type, &item))
    {
        if (die_name(&item).empty())
            return Problem{"is an unnamed struct; give it a name", ""}.in(&members[0]);
        std::vector<Dwarf_Die> pair = children(&item, DW_TAG_member);
        if (named_type(&members[1], "linkpy_dict_len")
            && (pair.size() != 2 || die_name(&pair[0]) != "key" || die_name(&pair[1]) != "value"))
            return Problem{"the items of a dict must be structs of key and value", ""}.in(&members[0]);
        if (how == LENT && die_name(type).empty() && named_type(&members[1], "linkpy_dict_len"))
            return UNNAMED;
        const Problem p = structure(&item);
        return p ? p.in(&members[0]) : p;
    }

    if (std::ranges::any_of(members, [](Dwarf_Die m) { Dwarf_Die t, fn; return peeled_type(&m, &t) && pointed_function(&t, &fn); }))
    {
        std::vector<Dwarf_Die> fns = functions_of(type);
        if (fns.empty())
            return {"has a function pointer but is not just functions and their void *self", ""};
        functions = true;
        for (Dwarf_Die &fn : fns)
            if (const Problem p = function(&fn, fns.size() == 1 ? "its function" : "function '" + die_name(&fn) + "'"))
                return p;
        return {};
    }

    if (Dwarf_Die tag, arms; tagged_parts(type, &tag, &arms))
    {
        if (const std::string why = tag_refusal(tag, arms); !why.empty())
            return {why, ""};
        for (Dwarf_Die &arm : children(&arms, DW_TAG_member))
            if (const Problem p = value(&arm))
                return p.in(&arm).in(&members[1]);
        return {};
    }

    if (how == LENT && die_name(type).empty())
        return UNNAMED;
    return each_member();
}

Problem ToPython::function(Dwarf_Die *member, const std::string &which)
{
    Dwarf_Die t, fn, ret;
    peeled_type(member, &t);
    pointed_function(&t, &fn);
    std::vector<Dwarf_Die> params = children(&fn, DW_TAG_formal_parameter);
    if (!children(&fn, DW_TAG_unspecified_parameters).empty())
        return {which + " is variadic or has no prototype", ""};
    if (params.empty() || !void_pointer(&params[0]))
        return {which + " does not take void *self first", ""};
    for (std::size_t i = 1, argument = 1; i < params.size(); ++i, ++argument)
    {
        std::set<Dwarf_Off> checked;
        const bool with_len = has_len(params, i);
        if (!with_len && optional_number(&params[i]))
            continue;
        if (const Problem p = with_len ? counted_from_python(&params[i], checked) : from_python(&params[i], checked))
            return {"argument " + std::to_string(argument) + " of " + which + ", '" + referenced_type(&params[i]) + "': " + p.text(), ""};
        i += with_len;
    }
    if (peeled_type(&fn, &ret))
    {
        const bool unnamed = dwarf_tag(&ret) == DW_TAG_structure_type && referenced_type(&fn) == "void";
        const How outer = std::exchange(how, GIVEN);
        const Problem p = unnamed ? Problem{"is an unnamed struct; give it a name", ""} : value(&fn);
        how = outer;
        if (p)
            return {which + " returns '" + referenced_type(&fn) + "': " + p.text(), ""};
    }
    return {};
}

// Why a parameter's type cannot become a Python value, "" if it can.
std::string value_refusal(Dwarf_Die *owner, FunLinkEntry &entry)
{
    Dwarf_Die t, tag, arms;
    if (peeled_type(owner, &t) && dwarf_tag(&t) == DW_TAG_structure_type && die_name(&t).empty()
        && (!tagged_parts(&t, &tag, &arms) || referenced_type(owner) == "void"))
        return "is an unnamed struct; give it a name";
    ToPython check;
    const Problem p = check.value(owner);
    entry.takes_functions |= check.functions;
    return p.text();
}

// Whether `owner` is a pointer to a struct, but no Python object.
bool points_to_struct(Dwarf_Die *owner)
{
    Dwarf_Die t, pointee;
    return !named_type(owner, "linkpy_object") && peeled_type(owner, &t) && dwarf_tag(&t) == DW_TAG_pointer_type
        && peeled_type(&t, &pointee) && dwarf_tag(&pointee) == DW_TAG_structure_type;
}

// Why Python cannot get what the pointer `owner` points to by reference, "" if it can.
std::string lent_refusal(Dwarf_Die *owner, bool with_len, FunLinkEntry &entry)
{
    ToPython check{.how = ToPython::LENT};
    const Problem p = with_len ? check.counted(owner) : check.value(owner);
    entry.takes_functions |= check.functions;
    return p.text();
}

bool lendable(Dwarf_Die *owner)
{
    FunLinkEntry needs("", "", "", {});
    return points_to_struct(owner) && lent_refusal(owner, false, needs).empty();
}

// Fill `entry`'s refusal and what its types need from its subprogram.
void check_signature(Dwarf_Die *die, FunLinkEntry &entry)
{
    Dwarf_Die ret, tag, arms;
    const std::string returns = "return type '" + entry.return_type + "'";
    if (peeled_type(die, &ret) && tagged_parts(&ret, &tag, &arms))
    {
        entry.returns_tagged = true;
        std::set<Dwarf_Off> checking;
        const std::string why = tagged_refusal(&ret, checking, entry);
        if (!why.empty())
            entry.refusal = returns + ": " + why;
    }
    else if (contains_union(die))
        entry.refusal = returns + " has a union in it; a union can only be in a tagged struct that is returned";
    else if (contains_function(die))
        entry.refusal = returns + ": a function can only be returned in a tagged struct";
    else if (contains_linkpy_type(die))
        entry.refusal = returns + ": the types of linkpy.h cannot be returned to C";
    std::vector<Dwarf_Die> params = children(die, DW_TAG_formal_parameter);
    for (std::size_t i = 0; entry.refusal.empty() && i < params.size(); ++i)
    {
        const std::string which = "parameter '" + entry.params[i].second + "': ";
        if (has_len(params, i))
            entry.refusal = which + "a pointer with a linkpy_len cannot be passed to Python; pass a struct of them";
        if (has_len(params, i) || !new_value(&params[i]))
            continue;
        if (entry.new_value.empty())
            entry.new_value = which + "'" + entry.params[i].first + "'";
        if (const std::string why = value_refusal(&params[i], entry); !why.empty())
            entry.refusal = which + why;
    }
}

void collect_struct(Dwarf_Die *struct_die, const std::string &spelled, std::vector<StructDef> &out,
                    std::set<std::string> &seen);

// collect_struct for the structs by value in `type`, also in its unnamed members.
void collect_members(Dwarf_Die *type, std::vector<StructDef> &out, std::set<std::string> &seen)
{
    for (Dwarf_Die &m : children(type, DW_TAG_member))
    {
        Dwarf_Die t;
        if (!peeled_type(&m, &t) || (dwarf_tag(&t) != DW_TAG_structure_type && dwarf_tag(&t) != DW_TAG_union_type))
            continue;
        if (die_name(&t).empty() || dwarf_tag(&t) == DW_TAG_union_type)
            collect_members(&t, out, seen);
        else
            collect_struct(&t, type_name(&t), out, seen);
    }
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
    std::string n = tagged && dwarf_diename(struct_die) == nullptr ? spelled : die_name(struct_die);
    for (const std::string qualifier : {"const ", "volatile "})
        if (n.starts_with(qualifier))
            n.erase(0, qualifier.size());
    if (n.empty() || seen.count(n))
        return;
    seen.insert(n);

    StructDef def;
    def.name = n;

    if (tagged)
    {
        for (Dwarf_Die &m : children(struct_die, DW_TAG_member))
            def.fields.push_back(declaration(&m, die_name(&m), def.fields.empty()));
        collect_members(struct_die, out, seen);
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
            const std::string mname = die_name(&member);
            def.fields.push_back(plain_declaration(&member, (cxx_keyword(mname) ? "linkpy_kw_" : "") + mname));
        } while (dwarf_siblingof(&member, &member) == 0);
    }

    collect_members(struct_die, out, seen); // dependencies before the dependent
    out.push_back(std::move(def));
}

void collect_each(std::vector<Dwarf_Die> &owners, std::vector<StructDef> &out, std::set<std::string> &seen,
                  std::set<Dwarf_Off> &walked, bool members = false);

// collect_struct for all the structs a value of `owner`'s type leads to: by
// value, as items of an array and in the signatures of functions.
void collect_reachable(Dwarf_Die *owner, std::vector<StructDef> &out, std::set<std::string> &seen,
                       std::set<Dwarf_Off> &walked)
{
    Dwarf_Die type, fn, item;
    if (!peeled_type(owner, &type))
        return;
    if (Dwarf_Die pointee; lendable(owner)
        || (dwarf_tag(&type) == DW_TAG_pointer_type && peeled_type(&type, &pointee) && is_method_struct(&pointee)))
        return collect_reachable(&type, out, seen, walked);
    if (pointed_function(&type, &fn))
    {
        collect_reachable(&fn, out, seen, walked);
        std::vector<Dwarf_Die> params = children(&fn, DW_TAG_formal_parameter);
        collect_each(params, out, seen, walked);
        return;
    }
    if ((dwarf_tag(&type) != DW_TAG_structure_type && dwarf_tag(&type) != DW_TAG_union_type)
        || !walked.insert(dwarf_dieoffset(&type)).second)
        return;
    if (dwarf_tag(&type) == DW_TAG_structure_type)
        collect_struct(&type, referenced_type(owner), out, seen);
    std::vector<Dwarf_Die> members = children(&type, DW_TAG_member);
    if (Dwarf_Die items; array_item(&type, &item) && peeled_type(&members[0], &items))
        return collect_reachable(&items, out, seen, walked);
    collect_each(members, out, seen, walked, true);
}

// The same for members or parameters, of which a pointer with a linkpy_len leads to structs.
void collect_each(std::vector<Dwarf_Die> &owners, std::vector<StructDef> &out, std::set<std::string> &seen,
                  std::set<Dwarf_Off> &walked, bool members)
{
    for (std::size_t i = 0; i < owners.size(); ++i)
    {
        Dwarf_Die t;
        const bool pointer = has_len(owners, i) || (members && points_to_struct(&owners[i]));
        collect_reachable(pointer && peeled_type(&owners[i], &t) ? &t : &owners[i], out, seen, walked);
    }
}

// A parameter's or result's type as the trampolines name it: an enum by its
// integer type and linkpy_object without its typedef, which they do not have.
std::string signature_type(Dwarf_Die *owner)
{
    Dwarf_Die t;
    return named_type(owner, "linkpy_object")
        || (peeled_type(owner, &t) && dwarf_tag(&t) == DW_TAG_enumeration_type) ? cxx_type(owner) : referenced_type(owner);
}

FunLinkEntry entry_from_subprogram(Dwarf_Die *die, const char *decl_file)
{
    const char *fname = dwarf_diename(die);
    std::string module = module_from_decl_file(decl_file);
    std::string return_type = signature_type(die);

    std::vector<std::pair<std::string, std::string>> params;
    Dwarf_Die child;
    if (dwarf_child(die, &child) == 0)
    {
        do
        {
            if (dwarf_tag(&child) != DW_TAG_formal_parameter)
                continue;
            std::string type = signature_type(&child);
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
    check_signature(die, entry);
    return entry;
}

// Calls visit(die, decl_file) for the functions and variables that the stub
// sources in the library at `path` define.
template <typename Visit>
void each_definition(const std::string &path, Visit visit)
{
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0)
    {
#ifdef DEBUG
        std::cerr << "dwarfmap: cannot open " << path << std::endl;
#endif
        return;
    }

    Dwarf *dbg = dwarf_begin(fd, DWARF_C_READ);
    if (dbg == nullptr)
    {
#ifdef DEBUG
        std::cerr << "dwarfmap: no DWARF in " << path << std::endl;
#endif
        close(fd);
        return;
    }

    Dwarf_Off off = 0;
    Dwarf_Off next_off = 0;
    size_t header_size = 0;
    while (dwarf_nextcu(dbg, off, &next_off, &header_size,
                        nullptr, nullptr, nullptr) == 0)
    {
        Dwarf_Die cu;
        Dwarf_Die child;
        if (dwarf_offdie(dbg, off + header_size, &cu) != nullptr && dwarf_child(&cu, &child) == 0)
        {
            do
            {
                // A function's definition carries DW_AT_low_pc (a bare
                // declaration does not), a variable's DW_AT_location, and the
                // decl-file marks it as one of ours.
                const int tag = dwarf_tag(&child);
                if (!(tag == DW_TAG_subprogram && dwarf_hasattr(&child, DW_AT_low_pc))
                    && !(tag == DW_TAG_variable && dwarf_hasattr(&child, DW_AT_location)))
                    continue;
                const char *decl_file = dwarf_decl_file(&child);
                if (dwarf_diename(&child) != nullptr && is_stub_decl_file(decl_file))
                    visit(child, decl_file);
            } while (dwarf_siblingof(&child, &child) == 0);
        }
        off = next_off;
    }

    dwarf_end(dbg);
    close(fd);
}

// Whether a definition is a function to link, not one of linkpy.h's or linkpy_dlfcn.h's.
bool is_python_function(Dwarf_Die *die)
{
    static const std::set<std::string> own = {"linkpy_release", "linkpy_raise", "linkpy_module_open", "linkpy_module_close",
                                              "linkpy_is_handle", "linkpy_python_home", "linkpy_symbol", "linkpy_cast_symbol", "linkpy_error"};
    return dwarf_tag(die) == DW_TAG_subprogram && !own.contains(die_name(die));
}

// The typedef of a function that pystubgen kept with a variable, and the type.
bool kept_type(Dwarf_Die *variable, Dwarf_Die *name, Dwarf_Die *fn)
{
    Dwarf_Attribute attr;
    Dwarf_Die pointer;
    return dwarf_tag(variable) == DW_TAG_variable && die_name(variable).starts_with("linkpy_type_")
        && peeled_type(variable, &pointer) && pointed_function(&pointer, fn)
        && dwarf_attr(&pointer, DW_AT_type, &attr) != nullptr && dwarf_formref_die(&attr, name) != nullptr;
}

// The name of a declaration that a variable of pystubgen's or linkpytypes' keeps, "" for others.
std::string declared_name(Dwarf_Die *variable)
{
    static const std::string prefix = "linkpy_name_";
    const std::string name = die_name(variable);
    return dwarf_tag(variable) == DW_TAG_variable && name.starts_with(prefix) ? name.substr(prefix.size()) : "";
}

// Writes types out so that the texts are equal exactly if the types are the same.
class Description
{
    std::set<std::string> written;
    bool known = true;

    static std::string number(Dwarf_Die *die, int attribute)
    {
        Dwarf_Attribute attr;
        Dwarf_Word n;
        return dwarf_attr(die, attribute, &attr) != nullptr && dwarf_formudata(&attr, &n) == 0 ? std::to_string(n) : "";
    }

    static std::string base(Dwarf_Die *die)
    {
        const std::string name = die_name(die), size = std::to_string(dwarf_bytesize(die));
        if (name == "char")
            return name;
        Dwarf_Attribute attr;
        Dwarf_Word encoding = 0;
        dwarf_formudata(dwarf_attr(die, DW_AT_encoding, &attr), &encoding);
        switch (encoding)
        {
        case DW_ATE_boolean: return "b" + size;
        case DW_ATE_float: return "f" + size;
        case DW_ATE_signed:
        case DW_ATE_signed_char: return "i" + size;
        case DW_ATE_unsigned:
        case DW_ATE_unsigned_char: return "u" + size;
        default: return name;
        }
    }

    std::string aggregate(Dwarf_Die *die, const std::string &kind)
    {
        const std::string tag = die_name(die), head = kind + (tag.empty() ? "" : " " + tag);
        if (!tag.empty() && !written.insert(head).second)
            return head;
        if (dwarf_hasattr(die, DW_AT_declaration))
            return head + ";";
        std::string text = head + "<" + std::to_string(dwarf_bytesize(die)) + ">{";
        for (Dwarf_Die &e : children(die, DW_TAG_enumerator))
            text += die_name(&e) + "=" + enumerator_value(&e) + ";";
        for (Dwarf_Die &m : children(die, DW_TAG_member))
        {
            const std::string bits = number(&m, DW_AT_bit_size), at = number(&m, DW_AT_data_member_location);
            text += die_name(&m) + "@" + (at.empty() ? "0" : at)
                + (bits.empty() ? "" : ":" + bits + "@" + number(&m, DW_AT_data_bit_offset)) + ":" + of(&m) + ";";
        }
        return text + "}";
    }

    static std::string dimensions(Dwarf_Die *array)
    {
        std::string dims;
        for (Dwarf_Die &d : children(array, DW_TAG_subrange_type))
        {
            const std::string count = number(&d, DW_AT_count), last = number(&d, DW_AT_upper_bound);
            dims += "[" + (last.empty() ? count : std::to_string(std::stoull(last) + 1)) + "]";
        }
        return dims;
    }

    // `owner`'s type; `parameter`: without the qualifiers that C does not count.
    std::string of(Dwarf_Die *owner, bool parameter = false)
    {
        static const std::set<std::string> linkpy_types = {"linkpy_latin1", "linkpy_utf8", "linkpy_len", "linkpy_dict_len",
                                                           "linkpy_self", "linkpy_object"};
        bool is_const = false, is_volatile = false, is_restrict = false, is_atomic = false;
        Dwarf_Attribute attr;
        Dwarf_Die t = *owner;
        const auto qualified = [&](const std::string &type) {
            return std::string(is_const && !parameter ? "const " : "") + (is_volatile && !parameter ? "volatile " : "")
                + (is_restrict && !parameter ? "restrict " : "") + (is_atomic ? "atomic " : "") + type;
        };
        while (dwarf_attr(&t, DW_AT_type, &attr) != nullptr && dwarf_formref_die(&attr, &t) != nullptr)
            switch (dwarf_tag(&t))
            {
            case DW_TAG_typedef:
                if (linkpy_types.contains(die_name(&t)))
                    return qualified(die_name(&t));
                break;
            case DW_TAG_const_type: is_const = true; break;
            case DW_TAG_volatile_type: is_volatile = true; break;
            case DW_TAG_restrict_type: is_restrict = true; break;
            case DW_TAG_atomic_type: is_atomic = true; break;
            case DW_TAG_base_type: return qualified(base(&t));
            case DW_TAG_pointer_type: return qualified("*" + of(&t));
            case DW_TAG_structure_type: return qualified(aggregate(&t, "struct"));
            case DW_TAG_union_type: return qualified(aggregate(&t, "union"));
            case DW_TAG_enumeration_type: return qualified(aggregate(&t, "enum"));
            case DW_TAG_array_type:
                known = known && !dwarf_hasattr(&t, DW_AT_GNU_vector);
                return qualified(dimensions(&t) + of(&t));
            case DW_TAG_subroutine_type:
            {
                std::string text = "(";
                for (Dwarf_Die &p : children(&t, DW_TAG_formal_parameter))
                    text += of(&p, true) + ",";
                if (!children(&t, DW_TAG_unspecified_parameters).empty())
                    text += "...";
                return text + ")" + of(&t);
            }
            default:
                known = false;
                return "";
            }
        return qualified("void");
    }

public:
    // The type that `owner` has, without its qualifiers; "" if there is one in it that is not known here.
    static std::string type_of(Dwarf_Die *owner)
    {
        Description d;
        const std::string text = d.of(owner, true);
        return d.known ? text : "";
    }
};

// What the pointer that the variable `kept` is points to.
std::string description(Dwarf_Die *kept)
{
    Dwarf_Die pointer;
    return peeled_type(kept, &pointer) ? Description::type_of(&pointer) : "";
}

} // namespace

std::vector<FunLinkEntry> load_dwarf_map(const std::string &path)
{
    std::vector<FunLinkEntry> linkmap;
    each_definition(path, [&](Dwarf_Die &die, const char *decl_file) {
        if (is_python_function(&die))
            linkmap.push_back(entry_from_subprogram(&die, decl_file));
    });
    return linkmap;
}

std::optional<std::vector<CastType>> load_dwarf_casts(const std::string &path)
{
    std::optional<std::vector<CastType>> casts;
    each_definition(path, [&](Dwarf_Die &die, const char *) {
        if (die_name(&die) == "linkpy_cast_symbol" && !casts)
            casts.emplace();
        Dwarf_Die name, fn;
        if (!kept_type(&die, &name, &fn))
            return;
        if (!casts)
            casts.emplace();
        const auto [before, after] = plain_declaration(&die, "");
        CastType cast{die_name(&name), before + after, "", description(&die)};
        if (cast.description.empty())
            cast.description = "? " + cast.name;
        const auto same = std::ranges::find(*casts, cast.name, &CastType::name);
        if (same != casts->end())
        {
            if (same->type != cast.type)
                same->refusal = "has two different types";
            return;
        }
        std::set<Dwarf_Off> checking;
        FunLinkEntry needs("", "", "", {});
        cast.refusal = function_refusal(&fn, "", checking, needs);
        casts->push_back(std::move(cast));
    });
    return casts;
}

std::vector<DeclaredName> load_dwarf_names(const std::string &path)
{
    std::vector<DeclaredName> names;
    each_definition(path, [&](Dwarf_Die &die, const char *decl_file) {
        Dwarf_Die pointer, t;
        const std::string name = declared_name(&die);
        if (name.empty() || !peeled_type(&die, &pointer) || !peeled_type(&pointer, &t))
            return;
        const bool is_struct = dwarf_tag(&t) == DW_TAG_structure_type;
        Dwarf_Die fn;
        const bool to_function = pointed_function(&t, &fn);
        const bool to_methods = dwarf_tag(&t) == DW_TAG_pointer_type && peeled_type(&t, &fn) && is_method_struct(&fn);
        if (!is_struct && !to_function && !to_methods && dwarf_tag(&t) != DW_TAG_subroutine_type)
            return;
        DeclaredName declared{.module = module_from_decl_file(decl_file), .name = name, .type = "", .refusal = "", .description = description(&die)};
        declared.is_struct = is_struct;
        if (to_methods)
            declared.refusal = "is a pointer to a struct of methods; declare the struct";
        else if (to_function)
            declared.refusal = "is a pointer to a function; declare it with a typedef of the function";
        else if (is_struct)
        {
            declared.type = type_name(&t);
            declared.refusal = struct_refusal(&t);
        }
        else
        {
            const auto [before, after] = plain_declaration(&die, "");
            declared.type = before + after;
            std::set<Dwarf_Off> checking;
            FunLinkEntry needs("", "", "", {});
            declared.refusal = function_refusal(&t, "", checking, needs);
        }
        if (declared.description.empty() && declared.refusal.empty())
            declared.refusal = "has a type that LinkPy does not know";
        names.push_back(std::move(declared));
    });
    return names;
}

std::vector<MethodStructType> load_dwarf_method_structs(const std::string &path)
{
    std::vector<MethodStructType> found;
    std::set<Dwarf_Off> walked;
    // `pointer`: what has the type of a pointer to a struct or to a function.
    const auto walk = [&](const auto &self, Dwarf_Die *pointer) -> void {
        Dwarf_Die t, pointee, fn;
        if (named_type(pointer, "linkpy_object") || !peeled_type(pointer, &t))
            return;
        if (pointed_function(&t, &fn))
            return self(self, &fn);
        if (dwarf_tag(&t) != DW_TAG_pointer_type || !peeled_type(&t, &pointee) || !is_method_struct(&pointee)
            || !walked.insert(dwarf_dieoffset(&pointee)).second)
            return;
        std::vector<Dwarf_Die> methods = children(&pointee, DW_TAG_member);
        found.push_back({type_name(&pointee), Description::type_of(&t), methods.size()});
        for (Dwarf_Die &m : methods)
            self(self, &m);
    };
    each_definition(path, [&](Dwarf_Die &die, const char *) {
        Dwarf_Die name, fn;
        if (kept_type(&die, &name, &fn) || !declared_name(&die).empty())
            walk(walk, &die);
    });
    std::set<std::string> descriptions;
    std::erase_if(found, [&](const MethodStructType &type) { return !descriptions.insert(type.description).second; });
    return found;
}

std::vector<StructDef> load_dwarf_structs(const std::string &path)
{
    std::vector<StructDef> structs;
    std::set<std::string> seen;
    std::set<Dwarf_Off> walked;
    each_definition(path, [&](Dwarf_Die &die, const char *) {
        Dwarf_Die s, name, fn;
        if (kept_type(&die, &name, &fn) || !declared_name(&die).empty())
            return collect_reachable(&die, structs, seen, walked);
        if (!is_python_function(&die))
            return;

        // Return type, then each parameter: collect any by-value struct.
        if (struct_type_of(&die, &s))
        {
            collect_struct(&s, referenced_type(&die), structs, seen);
            if (contains_union(&die))
                collect_reachable(&die, structs, seen, walked);
        }
        for (Dwarf_Die &param : children(&die, DW_TAG_formal_parameter))
        {
            if (!struct_type_of(&param, &s))
                continue;
            if (new_value(&param))
                collect_reachable(&param, structs, seen, walked);
            else
                collect_struct(&s, referenced_type(&param), structs, seen);
        }
    });
    return structs;
}

#pragma once
// A Python object as a C struct of its methods. The struct is in Python's memory and is
// an array of the functions, each a closure.
#include <span>
#include <string>
#include <string_view>
#include "pyclosure.hpp"

namespace linkpy::py {

inline std::span<void *> methods_at(void *address, std::size_t methods)
{
    return {static_cast<void **>(address), methods};
}

// The end of a function, or of a struct of methods.
inline void drop_functions(void *address, std::size_t methods)
{
    if (methods == 0)
        return drop_function(address);
    for (void *method : methods_at(address, methods))
        if (method != nullptr)
            drop_function(method);
    PyMem_Free(address);
}

// The generator gives a member another name if its own is a keyword in C++.
consteval std::string_view attribute_of(std::string_view member)
{
    constexpr std::string_view prefix = "linkpy_kw_";
    return member.starts_with(prefix) ? member.substr(prefix.size()) : member;
}

// nullptr with an exception set if an attribute is missing or cannot be called.
template <typename T>
void *methods_of(PyObject *object, Origin from)
{
    constexpr std::size_t count = members_of<T>().size();
    static_assert(sizeof(T) == count * sizeof(void *));
    void *made = PyMem_Calloc(count, sizeof(void *));
    if (made == nullptr)
        return PyErr_NoMemory();
    const std::string whole = std::string(from.module) + (*from.function != '\0' ? std::string(".") + from.function : "");
    std::size_t i = 0;
    bool failed = false;
    template for (constexpr auto member : members_of<T>())
    {
        if (failed)
            continue;
        constexpr const char *name = std::define_static_string(attribute_of(std::meta::identifier_of(member)));
        PyRef method(PyObject_GetAttrString(object, name));
        if (method.get() != nullptr && !PyCallable_Check(method.get()))
        {
            PyErr_Format(PyExc_TypeError, "'%s' is not callable", name);
            failed = true;
            continue;
        }
        void *function = method.get() == nullptr ? nullptr
            : ClosureMaker<typename[:std::meta::type_of(member):]>::make(method.get(), {whole.c_str(), name}, false);
        failed = function == nullptr;
        methods_at(made, count)[i++] = function;
    }
    if (!failed)
        return made;
    drop_functions(made, count);
    return nullptr;
}

} // namespace linkpy::py

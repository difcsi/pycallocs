#pragma once
// Structs of C functions and the void *self they take, as Python objects with
// those methods. Included by a linkstub with pycallback.hpp.
#include <array>
#include "pycallback.hpp"

namespace linkpy::py {

template <typename T>
struct Object
{
    PyObject_HEAD
    T functions;
    PyObject *held;   // the block that self points to, or nullptr
};

// The members that are functions: all but the void *self.
template <typename T>
consteval auto functions_of()
{
    std::vector<std::meta::info> members(members_of<T>().begin(), members_of<T>().end());
    members.pop_back();
    return std::define_static_array(members);
}

template <typename T, typename F>
consteval bool gives_items(bool named_next)
{
    if constexpr (requires { typename FunctionType<F>::Result; })
    {
        using R = typename FunctionType<F>::Result;
        if constexpr (is_tagged<R>() && FunctionType<F>::arguments == 0)
        {
            using Tag = [:std::meta::type_of(members_of<R>()[0]):];
            using Arms = [:std::meta::type_of(members_of<R>()[1]):];
            return named_next && std::meta::enumerators_of(^^Tag).size() == members_of<Arms>().size() + 2;
        }
    }
    return false;
}

// Whether M is the `next` that makes an object an iterator: it takes only the
// self and returns a tagged struct with a no-value tag.
template <typename T, std::meta::info M>
consteval bool is_iteration()
{
    using F = [:std::meta::type_of(M):];
    return gives_items<T, F>(std::meta::identifier_of(M) == "next");
}

template <typename T, std::meta::info M>
consteval const char *method_name()
{
    return std::define_static_string(std::string(struct_name<T>()) + "." + std::string(std::meta::identifier_of(M)));
}

template <typename T, std::meta::info M>
PyObject *method(PyObject *self, PyObject *const *args, Py_ssize_t given) noexcept
{
    using F = [:std::meta::type_of(M):];
    const T &functions = reinterpret_cast<Object<T> *>(self)->functions;
    return BoundCall<F>::call(functions.[:M:], functions.[:members_of<T>().back():], method_name<T, M>(), args, given);
}

template <typename T, std::meta::info M>
PyObject *iteration(PyObject *self) noexcept
{
    using F = [:std::meta::type_of(M):];
    const T &functions = reinterpret_cast<Object<T> *>(self)->functions;
    return BoundCall<F>::next(functions.[:M:], functions.[:members_of<T>().back():], method_name<T, M>());
}

template <typename T>
void destroy_object(PyObject *self)
{
    PyTypeObject *type = Py_TYPE(self);
    PyObject *held = reinterpret_cast<Object<T> *>(self)->held;
    PyObject_Free(self);
    Py_XDECREF(held);
    Py_DECREF(type);
}

// By reference each access makes a new one of the same functions: they are equal.
template <typename T>
PyObject *compare_objects(PyObject *self, PyObject *other, int op)
{
    if (Py_TYPE(self) != Py_TYPE(other) || (op != Py_EQ && op != Py_NE))
        Py_RETURN_NOTIMPLEMENTED;
    const bool equal = std::memcmp(&reinterpret_cast<Object<T> *>(self)->functions,
                                   &reinterpret_cast<Object<T> *>(other)->functions, sizeof(T)) == 0;
    return PyBool_FromLong(equal == (op == Py_EQ));
}

template <typename T>
Py_hash_t hash_object(PyObject *self)
{
    const auto *functions = reinterpret_cast<const char *>(&reinterpret_cast<Object<T> *>(self)->functions);
    const auto hash = static_cast<Py_hash_t>(std::hash<std::string_view>()({functions, sizeof(T)}));
    return hash == -1 ? -2 : hash;
}

template <typename T>
PyObject *make_type()
{
    static std::array<PyMethodDef, functions_of<T>().size() + 1> methods{};
    std::vector<PyType_Slot> slots{{Py_tp_dealloc, reinterpret_cast<void *>(destroy_object<T>)},
                                   {Py_tp_richcompare, reinterpret_cast<void *>(compare_objects<T>)},
                                   {Py_tp_hash, reinterpret_cast<void *>(hash_object<T>)},
                                   {Py_tp_methods, methods.data()}};
    std::size_t count = 0;
    template for (constexpr auto m : functions_of<T>())
    {
        if constexpr (is_iteration<T, m>())
        {
            slots.push_back({Py_tp_iter, reinterpret_cast<void *>(PyObject_SelfIter)});
            slots.push_back({Py_tp_iternext, reinterpret_cast<void *>(iteration<T, m>)});
        }
        else
            methods[count++] = {std::define_static_string(std::meta::identifier_of(m)),
                                reinterpret_cast<PyCFunction>(reinterpret_cast<void (*)()>(method<T, m>)), METH_FASTCALL, nullptr};
    }
    slots.push_back({0, nullptr});
    static constexpr const char *name =
        std::define_static_string("linkpy." + std::string(struct_name<T>()));
    PyType_Spec spec{name, sizeof(Object<T>), 0, Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION, slots.data()};
    return PyType_FromSpec(&spec);
}

template <typename T>
PyObject *object_to_python(const T &functions)
{
    template for (constexpr auto m : functions_of<T>())
        if (functions.[:m:] == nullptr)
            throw Unconvertible("its function '" + std::string(std::define_static_string(std::meta::identifier_of(m))) + "' is NULL");
    static PyObject *type = nullptr;
    if (type == nullptr)
        type = checked(make_type<T>());
    PyRef held(hold_self(functions));
    auto *object = PyObject_New(Object<T>, reinterpret_cast<PyTypeObject *>(type));
    checked(reinterpret_cast<PyObject *>(object));
    object->functions = functions;
    object->held = Py_XNewRef(held.get());
    return reinterpret_cast<PyObject *>(object);
}

} // namespace linkpy::py

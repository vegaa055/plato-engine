// The run-time type registry.
//
// One registration per type gives JSON and binary files, schema versions with
// migrations, and field access by name for tools such as the inspector:
//
//   struct ShipDef {            // a plain aggregate: no constructors, public members
//       f64 mass = 1000.0;
//       f64 max_thrust = 2000.0;
//   };
//
//   reflect::TypeRegistry types;
//   types.add<ShipDef>("sandbox.ShipDef", 2);
//   types.add_migration<ShipDef>(1, [](reflect::Json& doc) -> Result<> {
//       reflect::rename_field(doc, "thrust", "max_thrust"); // v1 called it "thrust"
//       return {};
//   });
//
//   auto ship = reflect::from_json<ShipDef>(types, text);   // reads v1 or v2 files
//
// Registered types are aggregates declared at namespace scope (glaze cannot reflect a
// type declared inside a function).
//
// Names are dotted ("plato.Transform", "sandbox.ShipDef") and must never change once
// files exist; versions start at 1 and go up by one with each incompatible change.
// The registry starts with the primitives (bool, integers, floats, strings, GLM vectors
// and quaternions), so every field of a registered struct made of those, or of other
// registered structs, has a known type.
#pragma once

#include <plato/reflect/binary.hpp>
#include <plato/reflect/json.hpp>
#include <plato/reflect/type_info.hpp>

#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

namespace plato::reflect {

namespace detail {

template <class T, usize I>
using field_type = std::remove_cvref_t<decltype(glz::get<I>(glz::to_tie(std::declval<T&>())))>;

template <class T, usize I>
void* access_field(void* object) {
    return std::addressof(glz::get<I>(glz::to_tie(*static_cast<T*>(object))));
}

[[nodiscard]] bool valid_type_name(std::string_view name) noexcept;

} // namespace detail

class TypeRegistry {
public:
    TypeRegistry();
    ~TypeRegistry();
    TypeRegistry(const TypeRegistry&) = delete;
    TypeRegistry& operator=(const TypeRegistry&) = delete;
    TypeRegistry(TypeRegistry&&) noexcept;
    TypeRegistry& operator=(TypeRegistry&&) noexcept;

    /// Registers an aggregate struct under a name and schema version. Fails if the name
    /// is malformed or taken, the type is already registered, or the version is 0.
    template <class T>
    Result<const TypeInfo*> add(std::string name, u32 version = 1);

    /// Adds the migration that upgrades documents of `from_version` to
    /// `from_version + 1`. Fails for an unknown type, a version out of range, or a
    /// migration already added.
    template <class T>
    Result<> add_migration(u32 from_version, MigrationFn migration) {
        return add_migration(type_key<T>(), from_version, migration);
    }
    Result<> add_migration(TypeKey type, u32 from_version, MigrationFn migration);

    template <class T>
    [[nodiscard]] const TypeInfo* find() const {
        return find_key(type_key<T>());
    }
    /// By "$type" name ("plato.Transform").
    [[nodiscard]] const TypeInfo* find(std::string_view name) const;
    /// By key, such as a FieldInfo's type. (Not an overload of find: a string literal
    /// would convert to a TypeKey before a string_view.)
    [[nodiscard]] const TypeInfo* find_key(TypeKey key) const;

    /// Every registered type, primitives first, in registration order.
    [[nodiscard]] std::vector<const TypeInfo*> types() const;
    [[nodiscard]] usize size() const noexcept { return types_.size(); }

private:
    template <class T>
    void add_primitive(std::string name);
    Result<const TypeInfo*> insert(TypeInfo info);

    std::vector<std::unique_ptr<TypeInfo>> types_;
    std::unordered_map<TypeKey, TypeInfo*> by_key_;
    std::map<std::string, TypeInfo*, std::less<>> by_name_;
};

template <class T>
Result<const TypeInfo*> TypeRegistry::add(std::string name, u32 version) {
    static_assert(glz::reflectable<T>,
                  "TypeRegistry::add<T>: T must be an aggregate (no constructors, public "
                  "members)");
    TypeInfo info;
    info.name = std::move(name);
    info.version = version;
    info.kind = TypeKind::Struct;
    info.key = type_key<T>();
    info.size = sizeof(T);
    info.alignment = alignof(T);
    [&info]<usize... I>(std::index_sequence<I...>) {
        (info.fields.push_back({.name = glz::reflect<T>::keys[I],
                                .type = type_key<detail::field_type<T, I>>(),
                                .access = &detail::access_field<T, I>}),
         ...);
    }(std::make_index_sequence<glz::reflect<T>::size>{});
    info.write_json = [](const TypeInfo& self, const void* object, const HeaderStrings& header) {
        return to_json(self, *static_cast<const T*>(object), header);
    };
    info.read_json = [](const TypeInfo& self, void* object, std::string_view text) {
        return from_json(self, *static_cast<T*>(object), text);
    };
    info.write_binary = [](const TypeInfo& self, const void* object) {
        return to_binary(self, *static_cast<const T*>(object));
    };
    info.read_binary = [](const TypeInfo& self, void* object, std::span<const std::byte> bytes) {
        return from_binary(self, *static_cast<T*>(object), bytes);
    };
    if constexpr (detail::validated<T>) {
        info.validate = [](const TypeInfo& self, const void* object) {
            return detail::validate(self, *static_cast<const T*>(object));
        };
    }
    return insert(std::move(info));
}

template <class T>
void TypeRegistry::add_primitive(std::string name) {
    TypeInfo info;
    info.name = std::move(name);
    info.kind = TypeKind::Primitive;
    info.key = type_key<T>();
    info.size = sizeof(T);
    info.alignment = alignof(T);
    static_cast<void>(insert(std::move(info)));
}

// --- Reading and writing through the registry ----------------------------------------

namespace detail {
Error unregistered(std::string_view cpp_type);
} // namespace detail

template <class T>
[[nodiscard]] Result<std::string> to_json(const TypeRegistry& registry, const T& value,
                                          const HeaderStrings& header = {}) {
    const TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return std::unexpected(detail::unregistered(glz::name_v<T>));
    }
    return to_json(*info, value, header);
}

/// A value of T read from a file of T's type (at any version up to the current one).
template <class T>
[[nodiscard]] Result<T> from_json(const TypeRegistry& registry, std::string_view text) {
    const TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return std::unexpected(detail::unregistered(glz::name_v<T>));
    }
    T value{};
    if (auto read = from_json(*info, value, text); !read) {
        return std::unexpected(std::move(read.error()));
    }
    return value;
}

template <class T>
[[nodiscard]] Result<std::vector<std::byte>> to_binary(const TypeRegistry& registry,
                                                       const T& value) {
    const TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return std::unexpected(detail::unregistered(glz::name_v<T>));
    }
    return to_binary(*info, value);
}

template <class T>
[[nodiscard]] Result<T> from_binary(const TypeRegistry& registry,
                                    std::span<const std::byte> bytes) {
    const TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return std::unexpected(detail::unregistered(glz::name_v<T>));
    }
    T value{};
    if (auto read = from_binary(*info, value, bytes); !read) {
        return std::unexpected(std::move(read.error()));
    }
    return value;
}

} // namespace plato::reflect

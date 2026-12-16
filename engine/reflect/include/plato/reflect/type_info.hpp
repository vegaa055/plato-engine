// What the run-time type registry knows about a type.
//
// A TypeInfo is built once, by TypeRegistry::add<T>() (registry.hpp), from glaze's
// compile-time reflection of an aggregate struct. It gives code that does not know T
// at compile time (the asset loader, world files, the inspector) everything it needs:
// the type's name and schema version, its fields with their names, types and
// addresses, its migrations, and type-erased JSON and binary read and write.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glaze/json/generic.hpp>

namespace plato::reflect {

/// A document being migrated: generic JSON (objects keep their key order).
using Json = glz::generic;

/// Header members to write after "$type": {{"$id", "sandbox.scene"}}. Keys start with '$'.
using HeaderStrings = std::vector<std::pair<std::string, std::string>>;

/// Identifies a C++ type within this program. Not stable across builds: files use
/// type names, never keys.
using TypeKey = const void*;

template <class T>
[[nodiscard]] TypeKey type_key() noexcept {
    static constexpr char tag = 0;
    return &tag;
}

enum class TypeKind : u8 {
    Primitive, ///< bool, numbers, strings, GLM vectors and quaternions
    Struct,    ///< a registered aggregate with fields
};

struct FieldInfo {
    std::string_view name; ///< the member's name, also its JSON key
    TypeKey type = nullptr;
    /// The field inside an object of the owning type.
    void* (*access)(void* object) = nullptr;
};

struct TypeInfo;

/// Upgrades a document by one schema version, in place. The document is the object's
/// fields, without "$type".
using MigrationFn = Result<> (*)(Json& document);

struct TypeInfo {
    std::string name; ///< "plato.Transform"
    u32 version = 0;  ///< schema version, from 1 (0 for primitives)
    TypeKind kind = TypeKind::Primitive;
    TypeKey key = nullptr;
    usize size = 0;
    usize alignment = 0;
    std::vector<FieldInfo> fields;
    /// migrations[i] upgrades version i + 1 to i + 2; null where none was added.
    std::vector<MigrationFn> migrations;

    // Type-erased reading and writing (structs only). `object` points to an instance.
    /// A document, as reflect::to_json: "$type", then `header` ("$id"), then the fields.
    Result<std::string> (*write_json)(const TypeInfo& info, const void* object,
                                      const HeaderStrings& header) = nullptr;
    Result<> (*read_json)(const TypeInfo& info, void* object, std::string_view text) = nullptr;
    Result<std::vector<std::byte>> (*write_binary)(const TypeInfo& info,
                                                   const void* object) = nullptr;
    Result<> (*read_binary)(const TypeInfo& info, void* object,
                            std::span<const std::byte> bytes) = nullptr;
    /// The type's own checks (its `validate()` member), or null if it has none. Every
    /// read runs them; editors (the inspector) can run them before applying a change.
    Result<> (*validate)(const TypeInfo& info, const void* object) = nullptr;

    /// "plato.Transform@1": what a file's "$type" holds.
    [[nodiscard]] std::string type_tag() const;
    [[nodiscard]] void* field(void* object, usize index) const {
        return fields[index].access(object);
    }
    [[nodiscard]] const void* field(const void* object, usize index) const {
        return fields[index].access(const_cast<void*>(object));
    }
};

} // namespace plato::reflect

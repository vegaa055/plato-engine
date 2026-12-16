#include <plato/reflect/registry.hpp>

#include <format>

namespace plato::reflect {

std::string TypeInfo::type_tag() const {
    return std::format("{}@{}", name, version);
}

namespace detail {

bool valid_type_name(std::string_view name) noexcept {
    if (name.empty() || name.front() == '.' || name.back() == '.') {
        return false;
    }
    char previous = 0;
    for (const char c : name) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (!letter && !digit && c != '_' && c != '.') {
            return false;
        }
        if (c == '.' && previous == '.') {
            return false;
        }
        previous = c;
    }
    return true;
}

Error unregistered(std::string_view cpp_type) {
    return Error{ErrorCode::NotFound,
                 std::format("the C++ type {} is not registered with reflect", cpp_type)};
}

} // namespace detail

TypeRegistry::TypeRegistry() {
    add_primitive<bool>("bool");
    add_primitive<i32>("i32");
    add_primitive<u32>("u32");
    add_primitive<i64>("i64");
    add_primitive<u64>("u64");
    add_primitive<f32>("f32");
    add_primitive<f64>("f64");
    add_primitive<std::string>("string");
    add_primitive<vec2>("vec2");
    add_primitive<vec3>("vec3");
    add_primitive<vec4>("vec4");
    add_primitive<dvec2>("dvec2");
    add_primitive<dvec3>("dvec3");
    add_primitive<dvec4>("dvec4");
    add_primitive<quat>("quat");
    add_primitive<dquat>("dquat");
}

TypeRegistry::~TypeRegistry() = default;
TypeRegistry::TypeRegistry(TypeRegistry&&) noexcept = default;
TypeRegistry& TypeRegistry::operator=(TypeRegistry&&) noexcept = default;

Result<const TypeInfo*> TypeRegistry::insert(TypeInfo info) {
    if (!detail::valid_type_name(info.name)) {
        return fail(ErrorCode::InvalidArgument,
                    "invalid type name '{}': use letters, digits, '_' and '.' separators",
                    info.name);
    }
    if (info.kind == TypeKind::Struct && info.version == 0) {
        return fail(ErrorCode::InvalidArgument, "{}: schema versions start at 1", info.name);
    }
    if (by_name_.contains(info.name)) {
        return fail(ErrorCode::AlreadyExists, "a type named {} is already registered", info.name);
    }
    if (by_key_.contains(info.key)) {
        return fail(ErrorCode::AlreadyExists, "{}: this C++ type is already registered as {}",
                    info.name, by_key_.at(info.key)->name);
    }
    types_.push_back(std::make_unique<TypeInfo>(std::move(info)));
    TypeInfo* added = types_.back().get();
    by_key_.emplace(added->key, added);
    by_name_.emplace(added->name, added);
    return added;
}

Result<> TypeRegistry::add_migration(TypeKey type, u32 from_version, MigrationFn migration) {
    const auto found = by_key_.find(type);
    if (found == by_key_.end()) {
        return fail(ErrorCode::NotFound, "add_migration: the type is not registered");
    }
    TypeInfo& info = *found->second;
    if (migration == nullptr) {
        return fail(ErrorCode::InvalidArgument, "{}: add_migration with no function", info.name);
    }
    if (info.kind != TypeKind::Struct || from_version == 0 || from_version >= info.version) {
        return fail(ErrorCode::InvalidArgument,
                    "{}: no migration from version {} (the current version is {})", info.name,
                    from_version, info.version);
    }
    info.migrations.resize(info.version - 1);
    MigrationFn& slot = info.migrations[from_version - 1];
    if (slot != nullptr) {
        return fail(ErrorCode::AlreadyExists, "{}: the migration from version {} already exists",
                    info.name, from_version);
    }
    slot = migration;
    return {};
}

const TypeInfo* TypeRegistry::find_key(TypeKey key) const {
    const auto found = by_key_.find(key);
    return found != by_key_.end() ? found->second : nullptr;
}

const TypeInfo* TypeRegistry::find(std::string_view name) const {
    const auto found = by_name_.find(name);
    return found != by_name_.end() ? found->second : nullptr;
}

std::vector<const TypeInfo*> TypeRegistry::types() const {
    std::vector<const TypeInfo*> all;
    all.reserve(types_.size());
    for (const auto& info : types_) {
        all.push_back(info.get());
    }
    return all;
}

} // namespace plato::reflect

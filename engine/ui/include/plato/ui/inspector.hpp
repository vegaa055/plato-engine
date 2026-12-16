// The inspector: a window that shows and edits the running world and its definitions,
// generated entirely from reflection. A new component or definition type needs no UI
// code: register it with reflect (and, for components, ComponentTypes) and it appears.
//
//   ui::Inspector inspector;
//   per frame, between ui->begin_frame() and ui->end_frame(), with no systems running:
//       inspector.draw({.world = &world, .components = &components, .assets = &assets},
//                      &show_inspector);
//
// Entities: the world's hierarchy as a tree (or a filtered list), and the selected
// entity's name, its saved components (edited in place, field by field, or as JSON),
// and the run-time components it also has (read-only: they are derived). An edit that
// fails the type's validate() is undone, and the error shown. Components can be added
// and removed, and entities destroyed. Editing a transform settles the entity where it
// now is, so it does not streak there.
//
// Definitions: the assets somebody holds. The inspector edits a copy: Apply publishes it
// to every handle at the next AssetRegistry::update(), like a hot reload; Save also
// writes it to the asset's file; Revert drops the edits.
#pragma once

#include <plato/core/id.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/world.hpp>

#include <memory>
#include <optional>
#include <string>

namespace plato::assets {
class AssetRegistry;
}

namespace plato::ui {

struct InspectorContext {
    ecs::World* world = nullptr;
    /// The components shown and edited (those a world file saves).
    const ecs::ComponentTypes* components = nullptr;
    /// Null: no Definitions tab.
    assets::AssetRegistry* assets = nullptr;
};

enum class InspectorTab : u8 { Entities, Definitions };

class Inspector {
public:
    Inspector();
    ~Inspector();
    Inspector(const Inspector&) = delete;
    Inspector& operator=(const Inspector&) = delete;
    Inspector(Inspector&&) noexcept;
    Inspector& operator=(Inspector&&) noexcept;

    /// The window. `open`: its close button clears it (null: no close button).
    void draw(const InspectorContext& context, bool* open = nullptr);

    [[nodiscard]] ecs::Entity selected() const noexcept;
    void select(ecs::Entity entity) noexcept;
    /// The definition shown in the Definitions tab (any edits to another are dropped).
    void select_asset(AssetId id) noexcept;
    /// Brings a tab to the front at the next draw.
    void show_tab(InspectorTab tab) noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

/// After a component was edited in place: runs its type's validate(); if that fails,
/// puts back `before` (the component as ComponentType::write gave it before the edit)
/// and returns the error. Then, if the entity has a transform, settles it and its
/// children where they now are. The inspector calls this after every edit.
Result<> finish_component_edit(ecs::World& world, const ecs::ComponentType& type,
                               ecs::Entity entity, std::string_view before);

/// Adds a component of `type` with its default values. Fails if the defaults do not
/// pass validate(). Replaces any the entity has.
Result<> add_default_component(ecs::World& world, const ecs::ComponentType& type,
                               ecs::Entity entity);

/// The entity's name (plato.Name), or "#<id>" for one without.
[[nodiscard]] std::string entity_label(const ecs::Registry& registry, ecs::Entity entity);

} // namespace plato::ui

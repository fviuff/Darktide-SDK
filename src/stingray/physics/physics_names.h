#pragma once
// The names Darktide's physics properties define (the game's one physics_properties resource): actor templates,
// shape templates, physics materials and collision filters. A unit naming one the game lacks gets no physics
// behaviour from it (an unknown shape template collides with nothing).
#include "stingray/physics/physx_cooking.h"

#include <cstdint>
#include <string>

namespace dtglb::stingray::physics {

struct PhysicsName {
    std::uint32_t id;
    const char* name;
};

#include "stingray/physics/physics_names.inc"

enum class PhysicsKind { ActorTemplate, ShapeTemplate, Material, CollisionFilter };

// whether Darktide has it ("#xxxxxxxx" names by hash); names, when not: the game's names of that kind, comma separated
inline bool darktide_has(PhysicsKind kind, const std::string& name, std::string* names = nullptr) {
    const auto check = [&](const auto& list) {
        const std::uint32_t id = template_id32(name);
        for (const auto& entry : list)
            if (entry.id == id) return true;
        if (names) {
            names->clear();
            for (const auto& entry : list) {
                if (entry.name[0] == '#') continue;
                if (!names->empty()) *names += ", ";
                *names += entry.name;
            }
        }
        return false;
    };
    switch (kind) {
    case PhysicsKind::ActorTemplate: return check(kActorTemplates);
    case PhysicsKind::ShapeTemplate: return check(kShapeTemplates);
    case PhysicsKind::Material: return check(kPhysicsMaterials);
    case PhysicsKind::CollisionFilter: return check(kCollisionFilters);
    }
    return false;
}

}  // namespace dtglb::stingray::physics

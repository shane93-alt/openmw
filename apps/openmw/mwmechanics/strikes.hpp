#ifndef OPENMW_MECHANICS_STRIKES_H
#define OPENMW_MECHANICS_STRIKES_H

#include <string_view>

#include <osg/Vec3f>

#include <components/esm3/effectlist.hpp>

#include "../mwworld/ptr.hpp"

namespace osg
{
    class Node;
}

namespace ESM
{
    struct MagicEffect;
}

/// What fights and spells look like, apart from what they do.
namespace MWMechanics::Strikes
{
    /// Somebody got hit
    /// @param type how the weapon was swung, see ESM::Weapon::AttackType
    /// @param flight the way an arrow came, or nullptr for everything held in a hand
    void hit(const MWWorld::Ptr& attacker, const MWWorld::Ptr& victim, const MWWorld::Ptr& weapon,
        const osg::Vec3f& hitPosition, int type, float strength, float damage, bool healthDamage,
        const osg::Vec3f* flight = nullptr);

    /// A swing that met nobody may still meet a wall
    void missed(const MWWorld::Ptr& attacker, const MWWorld::Ptr& weapon, int type, float strength);

    /// An arrow ends where there is nobody
    void landed(const osg::Vec3f& position, const osg::Vec3f& flight);

    void blocked(const MWWorld::Ptr& attacker, const MWWorld::Ptr& blocker, const MWWorld::Ptr& weapon);

    void update(float duration);
    void clear();

    /// @name Spells. Each returns true if the old picture of it is not needed any more.
    /// @{
    bool cast(const MWWorld::Ptr& caster, const ESM::MagicEffect& effect);
    bool coversHands();
    bool flies(osg::Node* node, const ESM::EffectList& effects);
    bool explodes(const ESM::MagicEffect& effect, const osg::Vec3f& position, float radius);
    bool takes(const MWWorld::Ptr& target, const ESM::MagicEffect& effect, bool isNew);
    /// The same for scripts, which only know the pictures
    bool replaces(std::string_view model, std::string_view texture, const osg::Vec3f& position, float scale);
    bool replacesOn(const MWWorld::Ptr& target, std::string_view model, std::string_view effectId);
    /// @}
}

#endif

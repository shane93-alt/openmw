#include "strikes.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <osg/Math>
#include <osg/Vec4f>

#include <components/esm3/loadarmo.hpp>
#include <components/esm3/loadcrea.hpp>
#include <components/esm3/loadmgef.hpp>
#include <components/esm3/loadnpc.hpp>
#include <components/esm3/loadskil.hpp>
#include <components/esm3/loadstat.hpp>
#include <components/esm3/loadweap.hpp>
#include <components/misc/constants.hpp>
#include <components/misc/resourcehelpers.hpp>
#include <components/misc/rng.hpp>
#include <components/misc/strings/algorithm.hpp>
#include <components/misc/strings/lower.hpp>
#include <components/settings/values.hpp>

#include "../mwbase/environment.hpp"
#include "../mwbase/soundmanager.hpp"
#include "../mwbase/world.hpp"

#include "../mwphysics/raycasting.hpp"

#include <components/sceneutil/positionattitudetransform.hpp>

#include "../mwrender/animation.hpp"
#include "../mwrender/camera.hpp"
#include "../mwrender/impacts.hpp"
#include "../mwrender/renderingmanager.hpp"

#include "../mwworld/class.hpp"
#include "../mwworld/esmstore.hpp"
#include "../mwworld/inventorystore.hpp"
#include "../mwworld/worldmodel.hpp"

#include "actorutil.hpp"
#include "combat.hpp"
#include "creaturestats.hpp"

namespace MWMechanics::Strikes
{
    namespace
    {
        using Element = MWRender::Impacts::Element;

        struct Bleeding
        {
            ESM::RefNum mActor;
            osg::Vec3f mColour;
            float mAge = 0.f;
            float mDead = 0.f;
        };
        std::vector<Bleeding> sBleeding;

        MWRender::Impacts* getImpacts()
        {
            MWRender::RenderingManager* const rendering = MWBase::Environment::get().getWorld()->getRenderingManager();
            return rendering != nullptr ? rendering->getImpacts() : nullptr;
        }

        float roll()
        {
            return Misc::Rng::rollClosedProbability();
        }

        osg::Vec3f unit(osg::Vec3f v)
        {
            v.normalize();
            return v;
        }

        osg::Quat facing(const MWWorld::Ptr& actor)
        {
            const ESM::Position& place = actor.getRefData().getPosition();
            return osg::Quat(place.rot[0], osg::Vec3f(-1, 0, 0)) * osg::Quat(place.rot[2], osg::Vec3f(0, 0, -1));
        }

        osg::Vec3f getEyes(const MWWorld::Ptr& actor)
        {
            MWBase::World* const world = MWBase::Environment::get().getWorld();
            if (actor == getPlayer() && world->isFirstPerson())
                return osg::Vec3f(world->getRenderingManager()->getCamera()->getPosition());
            osg::Vec3f eyes = actor.getRefData().getPosition().asVec3();
            eyes.z() += world->getHalfExtents(actor).z() * 2.f * Constants::TorsoHeight;
            return eyes;
        }

        /// 0 for red, 1 for the dust in bones, 2 for metal
        int getBloodType(const MWWorld::Ptr& actor)
        {
            if (actor.getType() == ESM::NPC::sRecordId)
                return actor.get<ESM::NPC>()->mBase->mBloodType;
            if (actor.getType() == ESM::Creature::sRecordId)
                return actor.get<ESM::Creature>()->mBase->mBloodType;
            return 0;
        }

        /// How hard the thing is that the blow meets: 0 skin and cloth, 1 leather and chain, 2 plate
        int getArmour(const MWWorld::Ptr& victim, float height)
        {
            if (!victim.getClass().hasInventoryStore(victim) || !victim.getClass().isNpc())
                return 0;
            const int slot = height > 0.88f ? MWWorld::InventoryStore::Slot_Helmet
                : height > 0.54f            ? MWWorld::InventoryStore::Slot_Cuirass
                : height > 0.22f            ? MWWorld::InventoryStore::Slot_Greaves
                                            : MWWorld::InventoryStore::Slot_Boots;
            MWWorld::InventoryStore& inventory = victim.getClass().getInventoryStore(victim);
            const MWWorld::ContainerStoreIterator worn = inventory.getSlot(slot);
            if (worn == inventory.end() || worn->getType() != ESM::Armor::sRecordId)
                return 0;
            const ESM::RefId skill = worn->getClass().getEquipmentSkill(*worn);
            return skill == ESM::Skill::HeavyArmor ? 2 : skill == ESM::Skill::MediumArmor ? 1 : 0;
        }

        bool isEdged(const MWWorld::Ptr& weapon)
        {
            if (weapon.isEmpty() || weapon.getType() != ESM::Weapon::sRecordId)
                return false;
            return weapon.getClass().getEquipmentSkill(weapon) != ESM::Skill::BluntWeapon;
        }

        /// The way a blow goes in the world
        osg::Vec3f getSwing(const osg::Vec3f& towards, int type)
        {
            const osg::Vec3f side = unit(towards ^ osg::Vec3f(0, 0, 1));
            if (type == ESM::Weapon::AT_Chop)
                return unit(towards * 0.8f + osg::Vec3f(0, 0, -0.45f) + side * (roll() - 0.5f) * 0.5f);
            if (type == ESM::Weapon::AT_Slash)
                return unit(towards * 0.65f - side * 0.8f + osg::Vec3f(0, 0, 0.1f));
            return towards;
        }

        void kick(const MWWorld::Ptr& who, float pitch, float yaw, float turn)
        {
            if (who != getPlayer() || !Settings::game().mWeightInHits)
                return;
            MWRender::Camera* const camera
                = MWBase::Environment::get().getWorld()->getRenderingManager()->getCamera();
            const float less = camera->getMode() == MWRender::Camera::Mode::FirstPerson ? 1.f : 0.6f;
            camera->kick(pitch * less, yaw * less, turn * less);
        }

        void hold(const MWWorld::Ptr& who, float seconds)
        {
            if (!Settings::game().mWeightInHits)
                return;
            if (MWRender::Animation* const animation = MWBase::Environment::get().getWorld()->getAnimation(who))
                animation->hold(seconds);
        }

        Element getElement(const ESM::MagicEffect& effect)
        {
            if (effect.mId == ESM::MagicEffect::FireDamage || effect.mId == ESM::MagicEffect::FireShield)
                return Element::Fire;
            if (effect.mId == ESM::MagicEffect::FrostDamage || effect.mId == ESM::MagicEffect::FrostShield)
                return Element::Frost;
            if (effect.mId == ESM::MagicEffect::ShockDamage || effect.mId == ESM::MagicEffect::LightningShield)
                return Element::Shock;
            if (effect.mId == ESM::MagicEffect::Poison)
                return Element::Poison;
            return Element::Arcane;
        }

        osg::Vec3f getColour(const ESM::MagicEffect& effect)
        {
            const osg::Vec4f colour = effect.getColor();
            return osg::Vec3f(colour.x(), colour.y(), colour.z());
        }

        bool hasSpells()
        {
            return Settings::game().mLivingSpells;
        }
    }

    void hit(const MWWorld::Ptr& attacker, const MWWorld::Ptr& victim, const MWWorld::Ptr& weapon,
        const osg::Vec3f& hitPosition, int type, float strength, float damage, bool healthDamage,
        const osg::Vec3f* flight)
    {
        if (victim.isEmpty() || !victim.isInCell())
            return;
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        const MWWorld::Ptr player = getPlayer();
        const osg::Vec3f feet = victim.getRefData().getPosition().asVec3();
        const osg::Vec3f half = world->getHalfExtents(victim);
        osg::Vec3f position = hitPosition;
        osg::Vec3f towards;
        if (flight != nullptr)
            towards = unit(*flight);
        else if (!attacker.isEmpty())
        {
            const osg::Vec3f eyes = getEyes(attacker);
            // They hit where they look
            const osg::Vec3f reach = facing(attacker) * osg::Vec3d(0, 260, 0);
            const MWPhysics::RayCastingResult found = world->getRayCasting()->castRay(
                eyes, eyes + reach, { attacker }, { victim }, MWPhysics::CollisionType_Actor);
            if (found.mHit)
                position = found.mHitPos;
            towards = position - eyes;
            towards.z() *= 0.5f;
            towards = unit(towards);
        }
        else
            towards = osg::Vec3f(0, 1, 0);
        // The space someone takes up is wider than the body in it
        const osg::Vec3f middle(feet.x(), feet.y(), position.z());
        position += (middle - position) * 0.45f;

        const float height = std::clamp((position.z() - feet.z()) / std::max(half.z() * 2.f, 1.f), 0.f, 1.f);
        const osg::Vec3f swing = flight != nullptr ? towards : getSwing(towards, type);
        const CreatureStats& stats = victim.getClass().getCreatureStats(victim);
        const float most = std::max(stats.getHealth().getModified(), 1.f);
        const float hurt = healthDamage ? std::clamp(damage / most, 0.f, 1.f) : 0.f;
        const float force = std::clamp(0.35f + 0.45f * strength + 0.9f * hurt, 0.f, 1.2f);

        MWRender::Impacts* const impacts = getImpacts();
        if (impacts != nullptr && damage > 0.f)
        {
            const int blood = getBloodType(victim);
            const int armour = getArmour(victim, height);
            const bool edged = isEdged(weapon) || flight != nullptr;
            if (!weapon.isEmpty() && (blood == 2 || (armour == 2) || (armour == 1 && roll() < 0.5f)))
                impacts->sparks(position - towards * 2.f, -towards, blood == 2 ? 0.8f : 0.45f + 0.3f * strength);
            if (healthDamage && blood == 0)
            {
                const osg::Vec3f colour(0.36f, 0.018f, 0.014f);
                float amount = 0.18f + 1.1f * hurt + 0.22f * strength;
                if (!edged)
                    amount *= weapon.isEmpty() ? 0.35f : 0.6f;
                if (armour > 0)
                    amount *= 0.7f;
                impacts->blood(position, swing, amount, colour);
                if (MWRender::Animation* const animation = world->getAnimation(victim))
                    animation->stain(position, osg::Vec4f(0.10f + 0.55f * std::min(amount, 1.f), 0, 0, 0));
                if (!attacker.isEmpty() && flight == nullptr)
                    if (MWRender::Animation* const animation = world->getAnimation(attacker))
                        animation->stainWeapon(osg::Vec4f((edged ? 0.22f : 0.14f) + 0.15f * amount, 0, 0, 0));
                if (attacker == player && flight == nullptr)
                    if (MWRender::Animation* const animation = world->getAnimation(attacker))
                        animation->stain(getEyes(attacker) - osg::Vec3f(0, 0, 25), osg::Vec4f(0.05f * amount, 0, 0, 0));
                MWBase::Environment::get().getWorldModel()->registerPtr(victim);
                const ESM::RefNum id = victim.getCellRef().getRefNum();
                const auto known = std::find_if(
                    sBleeding.begin(), sBleeding.end(), [&](const Bleeding& value) { return value.mActor == id; });
                if (known != sBleeding.end())
                    known->mAge = 0.f;
                else
                    sBleeding.push_back(Bleeding{ id, colour });
            }
            else if (healthDamage && blood == 1)
                impacts->chips(position, -towards, osg::Vec3f(0.62f, 0.58f, 0.50f), 0.4f + strength * 0.5f, false, swing);
        }

        if (!Settings::game().mWeightInHits || damage <= 0.f)
            return;
        if (MWRender::Animation* const animation = world->getAnimation(victim))
            animation->struck(swing, force * (weapon.isEmpty() && flight == nullptr ? 0.6f : 1.f), height);
        if (attacker == player && flight == nullptr)
        {
            hold(attacker, 0.045f + 0.05f * strength);
            hold(victim, 0.06f + 0.04f * strength);
            kick(attacker, type == ESM::Weapon::AT_Chop ? -0.012f * force : 0.007f * force,
                type == ESM::Weapon::AT_Slash ? 0.010f * force : 0.f,
                type == ESM::Weapon::AT_Slash ? -0.014f * force : 0.004f * force);
        }
        if (victim == player)
        {
            const osg::Vec3f forward = world->getRenderingManager()->getCamera()->getOrient() * osg::Vec3d(0, 1, 0);
            const osg::Vec3f right = world->getRenderingManager()->getCamera()->getOrient() * osg::Vec3d(1, 0, 0);
            kick(victim, 0.045f * force * -(swing * forward), 0.02f * force * (swing * right),
                0.055f * force * (swing * right));
        }
    }

    void missed(const MWWorld::Ptr& attacker, const MWWorld::Ptr& weapon, int type, float strength)
    {
        if (attacker.isEmpty() || weapon.isEmpty() || !attacker.isInCell())
            return;
        MWRender::Impacts* const impacts = getImpacts();
        if (impacts == nullptr)
            return;
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        const osg::Vec3f eyes = getEyes(attacker);
        const osg::Quat turned = facing(attacker);
        const float reach = std::min(getMeleeWeaponReach(attacker, weapon) * 0.85f, 150.f);
        const osg::Vec3f towards = turned * osg::Vec3d(0, 1, 0);
        const MWPhysics::RayCastingResult found = world->getRayCasting()->castRay(eyes, eyes + towards * reach,
            { attacker }, {},
            MWPhysics::CollisionType_World | MWPhysics::CollisionType_HeightMap | MWPhysics::CollisionType_Door
                | MWPhysics::CollisionType_Actor);
        if (!found.mHit || (!found.mHitObject.isEmpty() && found.mHitObject.getClass().isActor()))
            return;

        std::string model;
        if (!found.mHitObject.isEmpty())
            model = Misc::StringUtils::lowerCase(found.mHitObject.getClass().getModel(found.mHitObject).value());
        const auto has = [&](std::initializer_list<std::string_view> words) {
            return std::any_of(
                words.begin(), words.end(), [&](std::string_view word) { return model.find(word) != std::string::npos; });
        };
        osg::Vec3f normal = found.mHitNormal;
        if (normal * towards > 0.f)
            normal = -normal;
        const osg::Vec3f along = getSwing(towards, type);
        enum
        {
            Stone,
            Wood,
            Metal,
            Earth,
            Soft
        } material
            = Stone;
        if (found.mHitObject.isEmpty())
            material = Earth;
        else if (has({ "dwrv", "dwemer", "_metal", "iron", "steel", "anvil", "forge", "armor" }))
            material = Metal;
        else if (has({ "wood", "barrel", "crate", "chest", "table", "bench", "chair", "shelf", "door", "tree", "log",
                     "plank", "dock", "boat", "ship", "desk", "closet", "drawer", "cart", "fence", "furn_de", "furn_com",
                     "parasol", "shack" }))
            material = Wood;
        else if (has({ "rug", "bed", "curtain", "tapestry", "banner", "cloth", "sack", "pillow", "flora", "tent" }))
            material = Soft;

        MWBase::SoundManager* const sound = MWBase::Environment::get().getSoundManager();
        const bool blunt = !isEdged(weapon);
        switch (material)
        {
            case Stone:
                impacts->sparks(found.mHitPos, normal, 0.25f + 0.5f * strength);
                impacts->chips(found.mHitPos, normal, osg::Vec3f(0.46f, 0.43f, 0.39f), 0.4f + 0.6f * strength, !blunt, along);
                sound->playSound3D(found.mHitPos, ESM::RefId::stringRefId("Heavy Armor Hit"), 0.55f, 1.25f);
                break;
            case Metal:
                impacts->sparks(found.mHitPos, normal, 0.6f + 0.4f * strength);
                sound->playSound3D(found.mHitPos, ESM::RefId::stringRefId("Heavy Armor Hit"), 0.8f, 1.1f);
                break;
            case Wood:
                impacts->chips(found.mHitPos, normal, osg::Vec3f(0.40f, 0.28f, 0.17f), 0.4f + 0.6f * strength, !blunt, along);
                sound->playSound3D(found.mHitPos, ESM::RefId::stringRefId("Light Armor Hit"), 0.7f, 0.8f);
                break;
            case Earth:
                impacts->chips(found.mHitPos, normal, osg::Vec3f(0.33f, 0.27f, 0.20f), 0.5f + 0.5f * strength, false, along);
                sound->playSound3D(found.mHitPos, ESM::RefId::stringRefId("Light Armor Hit"), 0.4f, 0.65f);
                break;
            case Soft:
                return;
        }
        hold(attacker, 0.05f + 0.04f * strength);
        kick(attacker, 0.010f, 0.f, 0.012f * (roll() < 0.5f ? 1.f : -1.f));
    }

    void landed(const osg::Vec3f& position, const osg::Vec3f& flight)
    {
        MWRender::Impacts* const impacts = getImpacts();
        if (impacts == nullptr)
            return;
        const osg::Vec3f way = unit(flight);
        const MWPhysics::RayCastingResult found = MWBase::Environment::get().getWorld()->getRayCasting()->castRay(
            position - way * 20.f, position + way * 20.f,
            MWPhysics::CollisionType_World | MWPhysics::CollisionType_HeightMap | MWPhysics::CollisionType_Door);
        if (!found.mHit)
            return;
        const bool earth = found.mHitObject.isEmpty();
        impacts->chips(found.mHitPos, found.mHitNormal,
            earth ? osg::Vec3f(0.33f, 0.27f, 0.20f) : osg::Vec3f(0.44f, 0.40f, 0.35f), 0.3f, false, way);
        if (!earth && roll() < 0.6f)
            impacts->sparks(found.mHitPos, found.mHitNormal, 0.1f);
    }

    void blocked(const MWWorld::Ptr& attacker, const MWWorld::Ptr& blocker, const MWWorld::Ptr& weapon)
    {
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        osg::Vec3f towards = attacker.getRefData().getPosition().asVec3() - blocker.getRefData().getPosition().asVec3();
        towards.z() = 0.f;
        towards = unit(towards);
        osg::Vec3f position = blocker.getRefData().getPosition().asVec3() + towards * 28.f;
        position.z() += world->getHalfExtents(blocker).z() * 1.35f;
        // Shields are held on the left arm
        position += (osg::Vec3f(0, 0, 1) ^ towards) * -9.f;
        MWRender::Impacts* const impacts = getImpacts();
        if (impacts != nullptr && !weapon.isEmpty())
            impacts->sparks(position, towards, 0.6f);
        if (!Settings::game().mWeightInHits)
            return;
        if (MWRender::Animation* const animation = world->getAnimation(blocker))
            animation->struck(-towards, 0.5f, 0.7f);
        hold(attacker, 0.08f);
        kick(attacker, 0.014f, 0.f, 0.012f);
        kick(blocker, 0.016f, 0.f, 0.f);
    }

    void update(float duration)
    {
        if (sBleeding.empty())
            return;
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        for (Bleeding& bleeding : sBleeding)
        {
            bleeding.mAge += duration;
            const MWWorld::Ptr actor = MWBase::Environment::get().getWorldModel()->getPtr(bleeding.mActor);
            if (actor.isEmpty() || !actor.isInCell() || !actor.getClass().isActor())
            {
                bleeding.mAge = 1e6f;
                continue;
            }
            if (!actor.getClass().getCreatureStats(actor).isDead())
                continue;
            bleeding.mAge = 0.f;
            bleeding.mDead += duration;
            if (bleeding.mDead < 1.7f)
                continue;
            bleeding.mAge = 1e6f;
            MWRender::Impacts* const impacts = getImpacts();
            const MWRender::Animation* const animation = world->getAnimation(actor);
            if (impacts == nullptr || animation == nullptr)
                continue;
            osg::Vec3f place = actor.getRefData().getPosition().asVec3();
            for (const std::string_view name : { "bip01 spine2", "bip01 spine1", "bip01 spine", "bip01" })
                if (const osg::Node* const node = animation->getNode(name))
                {
                    const osg::NodePathList paths = node->getParentalNodePaths();
                    if (!paths.empty())
                        place = osg::computeLocalToWorld(paths[0]).getTrans();
                    break;
                }
            const osg::Vec3f half = world->getHalfExtents(actor);
            impacts->pool(place, std::clamp(std::max(half.x(), half.y()) * 1.5f, 16.f, 70.f), bleeding.mColour);
        }
        std::erase_if(sBleeding, [](const Bleeding& bleeding) { return bleeding.mAge > 25.f; });
    }

    void clear()
    {
        sBleeding.clear();
    }

    bool cast(const MWWorld::Ptr& caster, const ESM::MagicEffect& effect)
    {
        MWRender::Impacts* const impacts = hasSpells() ? getImpacts() : nullptr;
        if (impacts == nullptr || caster.isEmpty())
            return false;
        MWRender::Animation* const animation = MWBase::Environment::get().getWorld()->getAnimation(caster);
        if (animation == nullptr)
            return false;
        const Element element = getElement(effect);
        const osg::Vec3f colour = getColour(effect);
        bool found = false;
        for (const std::string_view name : { "bip01 l hand", "bip01 r hand" })
            if (const osg::Node* const node = animation->getNode(name))
            {
                impacts->stream(element, colour, const_cast<osg::Node*>(node), osg::Vec3f(0, 0, 1), osg::Vec3f(4, 4, 4),
                    0.62f, 1.15f, true);
                found = true;
            }
        if (!found)
        {
            const osg::Vec3f half = MWBase::Environment::get().getWorld()->getHalfExtents(caster);
            if (osg::Node* const base = caster.getRefData().getBaseNode())
                impacts->stream(element, colour, base, osg::Vec3f(0, 0, half.z() * 1.2f), half * 0.7f, 0.9f, 1.1f, true);
        }
        return element != Element::Arcane;
    }

    bool coversHands()
    {
        return hasSpells() && getImpacts() != nullptr;
    }

    bool flies(osg::Node* node, const ESM::EffectList& effects)
    {
        MWRender::Impacts* const impacts = hasSpells() ? getImpacts() : nullptr;
        if (impacts == nullptr || effects.mList.empty())
            return false;
        bool all = true;
        std::vector<Element> done;
        for (const ESM::IndexedENAMstruct& info : effects.mList)
        {
            const ESM::MagicEffect* const effect
                = MWBase::Environment::get().getESMStore()->get<ESM::MagicEffect>().find(info.mData.mEffectID);
            const Element element = getElement(*effect);
            if (element == Element::Arcane)
                all = false;
            if (std::find(done.begin(), done.end(), element) != done.end() || done.size() > 2)
                continue;
            impacts->stream(element, getColour(*effect), node, osg::Vec3f(), osg::Vec3f(5, 5, 5), 1.5f, 1e6f, done.empty());
            done.push_back(element);
        }
        return all;
    }

    bool explodes(const ESM::MagicEffect& effect, const osg::Vec3f& position, float radius)
    {
        MWRender::Impacts* const impacts = hasSpells() ? getImpacts() : nullptr;
        if (impacts == nullptr)
            return false;
        const Element element = getElement(effect);
        impacts->burst(element, getColour(effect), position, std::max(radius, 42.f));
        const float away = (position - getPlayer().getRefData().getPosition().asVec3()).length();
        const float close = std::clamp(1.f - away / (300.f + radius * 2.5f), 0.f, 1.f);
        if (close > 0.f && element != Element::Arcane && radius > 60.f)
            kick(getPlayer(), 0.03f * close, 0.f, 0.03f * close * (roll() < 0.5f ? 1.f : -1.f));
        return element != Element::Arcane;
    }

    bool takes(const MWWorld::Ptr& target, const ESM::MagicEffect& effect, bool isNew)
    {
        MWRender::Impacts* const impacts = hasSpells() ? getImpacts() : nullptr;
        if (impacts == nullptr || target.isEmpty())
            return false;
        const Element element = getElement(effect);
        if (element == Element::Arcane)
            return false;
        // Shields of fire are not wounds
        if (effect.mId == ESM::MagicEffect::FireShield || effect.mId == ESM::MagicEffect::FrostShield
            || effect.mId == ESM::MagicEffect::LightningShield)
            return false;
        osg::Node* const base = target.getRefData().getBaseNode();
        if (base == nullptr)
            return false;
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        const osg::Vec3f half = world->getHalfExtents(target);
        const bool isFresh = impacts->stream(element, getColour(effect), base, osg::Vec3f(0, 0, half.z()),
            osg::Vec3f(half.x() * 0.75f, half.y() * 0.75f, half.z() * 0.85f), std::clamp(half.z() / 50.f, 0.7f, 2.2f),
            isNew ? 1.5f : 0.5f, true);
        if (MWRender::Animation* const animation = world->getAnimation(target))
        {
            osg::Vec3f middle = target.getRefData().getPosition().asVec3();
            middle.z() += half.z() * 1.2f;
            const float amount = isNew && isFresh ? 0.55f : 0.02f;
            if (element == Element::Frost)
                animation->stain(middle, osg::Vec4f(0, amount, 0, 1));
            else if (element == Element::Fire || element == Element::Shock)
                animation->stain(middle, osg::Vec4f(0, 0, amount * (element == Element::Fire ? 1.f : 0.5f), 1));
            if (isNew && isFresh && Settings::game().mWeightInHits)
                animation->struck(facing(target) * osg::Vec3d(0, -1, 0), 0.5f, 0.75f);
        }
        if (isNew && isFresh && target == getPlayer())
            kick(target, 0.03f, 0.f, 0.03f * (roll() < 0.5f ? 1.f : -1.f));
        return true;
    }

    namespace
    {
        VFS::Path::Normalized getStatic(const ESM::RefId& id, std::string_view otherwise)
        {
            const ESM::Static* const found
                = MWBase::Environment::get().getESMStore()->get<ESM::Static>().search(id.empty() ? ESM::RefId::stringRefId(otherwise) : id);
            return found != nullptr ? Misc::ResourceHelpers::correctMeshPath(found->mModel.getNormalized())
                                    : VFS::Path::Normalized();
        }
    }

    bool replaces(std::string_view model, std::string_view texture, const osg::Vec3f& position, float scale)
    {
        // There is better blood
        if (model.find("bloodsplat") != std::string_view::npos)
            return getImpacts() != nullptr;
        // Scripts let steel meet steel with this name, there is no such picture
        if (model.find("remaster_clash") != std::string_view::npos)
        {
            if (MWRender::Impacts* const impacts = getImpacts())
                impacts->sparks(position, osg::Vec3f(0.f, 0.f, 1.f), std::clamp(scale, 0.1f, 2.f));
            return true;
        }
        if (!hasSpells() || getImpacts() == nullptr)
            return false;
        // Many spells share a picture. The one with the same particles as well fits best.
        const ESM::MagicEffect* best = nullptr;
        for (const ESM::MagicEffect& effect : MWBase::Environment::get().getESMStore()->get<ESM::MagicEffect>())
        {
            if (getStatic(effect.mArea, "VFX_DefaultArea").value() != model)
                continue;
            const bool same = Misc::StringUtils::ciEqual(effect.mParticle.getOriginal(), texture);
            if (best == nullptr || same)
                best = &effect;
            if (same && getElement(effect) != Element::Arcane)
                break;
        }
        if (best == nullptr)
            return false;
        // Twice the area in feet, or 1 for a spell without any
        explodes(*best, position, scale > 1.f ? scale * 0.5f * Constants::UnitsPerFoot : 0.f);
        return true;
    }

    bool replacesOn(const MWWorld::Ptr& target, std::string_view model, std::string_view effectId)
    {
        if (!hasSpells() || effectId.empty() || target.isEmpty())
            return false;
        for (const ESM::MagicEffect& effect : MWBase::Environment::get().getESMStore()->get<ESM::MagicEffect>())
            if (Misc::StringUtils::ciEqual(effect.mId.getRefIdString(), effectId)
                || Misc::StringUtils::ciEqual(effect.mId.serializeText(), effectId))
                return getStatic(effect.mHit, "VFX_DefaultHit").value() == model && takes(target, effect, true);
        return false;
    }
}

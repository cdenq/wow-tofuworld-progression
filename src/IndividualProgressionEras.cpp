// Tofu Worldview: vanilla, TBC, and Wrath versions of the open world, by progression.
//
// The era bits divide phase 1: every player who is in phase 1 also carries the bit of its era, and a player whom a quest or an encounter takes out of phase 1 carries none, so those phases separate players as they always did. Spawns that every era shares stay in phase 1 and carry all three bits, so they fight, help, and find the era-only ones; a spawn that belongs to some eras only has just those era bits (the tofu_*_eras_* files in wow-tofuworld-internal, sql/db_world).
// With IndividualProgression.Tofu.Eras.Enable = 0 everyone gets the Wrath bit, which is the 3.3.5a world.
#include "Chat.h"
#include "Creature.h"
#include "GlobalScript.h"
#include "Group.h"
#include "IndividualProgression.h"
#include "Pet.h"
#include "Player.h"
#include "UnitScript.h"

namespace
{
    constexpr uint32 ERA_PHASE_SHIFT = 22; // phases 1 << 22 vanilla, 1 << 23 TBC, 1 << 24 Wrath
    constexpr uint32 ERA_PHASE_ALL = 7u << ERA_PHASE_SHIFT;

    char const* EraName(ProgressionEra era)
    {
        switch (era)
        {
            case ERA_VANILLA:
                return "Classic";
            case ERA_TBC:
                return "The Burning Crusade";
            default:
                return "Wrath of the Lich King";
        }
    }
}

ProgressionEra IndividualProgression::GetEra(Player const* player) const
{
    if (!enabled || !tofuEras || !player)
        return ERA_WRATH;
    if (player->IsQuestRewarded(66000 + PROGRESSION_TBC_TIER_5))
        return ERA_WRATH;
    return player->IsQuestRewarded(66000 + PROGRESSION_PRE_TBC) ? ERA_TBC : ERA_VANILLA;
}

// Puts the player (and, through Unit::SetPhaseMask, its pets and summons) into its era. Does nothing when it is already there.
void IndividualProgression::RefreshEra(Player* player) const
{
    if (!player || !player->IsInWorld() || player->IsGameMaster())
        return;

    uint32 const current = player->GetPhaseMask();
    uint32 const phase = current & ~ERA_PHASE_ALL;
    if (current == uint32(PHASEMASK_ANYWHERE) || !(phase & PHASEMASK_NORMAL)) // outside phase 1 a player has no era bit
        return;

    uint32 const eraBit = 1u << (ERA_PHASE_SHIFT + GetEra(player));
    if ((current & ERA_PHASE_ALL) == eraBit)
        return;

    player->SetPhaseMask(phase | eraBit, true);
    player->m_last_notify_position.Relocate(-5000.0f, -5000.0f, -5000.0f); // as the core's phase auras do, so everything around is looked at again
}

namespace
{
    uint32 WithEra(uint32 phaseMask, Player const* player)
    {
        uint32 const base = phaseMask & ~ERA_PHASE_ALL;
        if (base & PHASEMASK_NORMAL)
            return base | (1u << (ERA_PHASE_SHIFT + sIndividualProgression->GetEra(player)));
        return base ? base : phaseMask;
    }

    // The mask an object really gets when the game asks for phaseMask.
    uint32 EraMask(WorldObject const* object, uint32 phaseMask)
    {
        if (phaseMask == uint32(PHASEMASK_ANYWHERE))
            return phaseMask;

        if (Player const* player = object->ToPlayer())
            return WithEra(phaseMask, player);

        if (Creature const* creature = object->ToCreature())
        {
            // A pet is always where its owner is, also right after an era-only beast was tamed.
            if (creature->IsPet())
            {
                Player const* owner = static_cast<Pet const*>(creature)->GetOwner();
                return owner ? owner->GetPhaseMask() : phaseMask;
            }

            // An era-only spawn never leaves its era, also when a player charms it and passes on its own phase.
            CreatureData const* data = creature->GetCreatureData();
            if (data && !(data->phaseMask & PHASEMASK_NORMAL) && (data->phaseMask & ERA_PHASE_ALL))
                return data->phaseMask;

            // Totems, guardians, and other summons in the world follow their owner. While they are created they take the summoner's mask, which already has the bit.
            if (creature->IsInWorld() && creature->GetCharmerOrOwnerGUID().IsPlayer())
            {
                Player const* owner = creature->GetCharmerOrOwnerPlayerOrPlayerItself();
                return owner ? WithEra(phaseMask, owner) : phaseMask;
            }
        }
        else if (!object->ToGameObject())
            return phaseMask;

        // Shared creatures and objects belong to every era.
        if ((phaseMask & PHASEMASK_NORMAL) && !(phaseMask & ERA_PHASE_ALL))
            return phaseMask | ERA_PHASE_ALL;
        return phaseMask;
    }
}

class IndividualProgressionEras_GlobalScript : public GlobalScript
{
public:
    IndividualProgressionEras_GlobalScript() : GlobalScript("IndividualProgressionEras_GlobalScript", { GLOBALHOOK_ON_BEFORE_WORLDOBJECT_SET_PHASEMASK }) { }

    void OnBeforeWorldObjectSetPhaseMask(WorldObject const* object, uint32& /*oldPhaseMask*/, uint32& newPhaseMask, bool& /*useCombinedPhases*/, bool& /*update*/) override
    {
        newPhaseMask = EraMask(object, newPhaseMask);
    }
};

class IndividualProgressionEras_UnitScript : public UnitScript
{
public:
    IndividualProgressionEras_UnitScript() : UnitScript("IndividualProgressionEras_UnitScript", true, { UNITHOOK_CAN_SET_PHASE_MASK }) { }

    // The core skips a change to the mask a unit already has; its test does not know the era bits.
    bool CanSetPhaseMask(Unit const* unit, uint32 newPhaseMask, bool /*update*/) override
    {
        return EraMask(unit, newPhaseMask) != unit->GetPhaseMask();
    }
};

class IndividualProgressionEras_PlayerScript : public PlayerScript
{
public:
    IndividualProgressionEras_PlayerScript() : PlayerScript("IndividualProgressionEras_PlayerScript", { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_MAP_CHANGED, PLAYERHOOK_ON_UPDATE_ZONE }) { }

    void OnPlayerLogin(Player* player) override { sIndividualProgression->RefreshEra(player); }
    void OnPlayerMapChanged(Player* player) override { sIndividualProgression->RefreshEra(player); }
    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override { sIndividualProgression->RefreshEra(player); }
};

class IndividualProgressionEras_GroupScript : public GroupScript
{
public:
    IndividualProgressionEras_GroupScript() : GroupScript("IndividualProgressionEras_GroupScript", { GROUPHOOK_ON_ADD_MEMBER }) { }

    void OnAddMember(Group* group, ObjectGuid guid) override
    {
        if (!sIndividualProgression->tofuEras || !group || group->isBGGroup() || group->isBFGroup())
            return;

        Player* added = ObjectAccessor::FindPlayer(guid);
        if (!added || sIndividualProgression->isBotAccount(added))
            return;

        ProgressionEra const era = sIndividualProgression->GetEra(added);
        for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
        {
            Player* member = itr->GetSource();
            if (!member || member == added || sIndividualProgression->isBotAccount(member))
                continue;

            ProgressionEra const other = sIndividualProgression->GetEra(member);
            if (other == era)
                continue;

            Warn(member, added, era);
            Warn(added, member, other);
        }
    }

private:
    static void Warn(Player* to, Player* about, ProgressionEra era)
    {
        if (to->GetSession())
            ChatHandler(to->GetSession()).PSendSysMessage("|cffff8000{} is in another era ({}).|r You will not see all of each other's mobs and NPCs in the open world.", about->GetName(), EraName(era));
    }
};

void AddSC_mod_individual_progression_eras()
{
    new IndividualProgressionEras_GlobalScript();
    new IndividualProgressionEras_UnitScript();
    new IndividualProgressionEras_PlayerScript();
    new IndividualProgressionEras_GroupScript();
}

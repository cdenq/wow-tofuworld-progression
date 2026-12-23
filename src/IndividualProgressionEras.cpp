// Tofu Worldview: vanilla, TBC, and Wrath versions of the open world, by progression.
//
// Every player carries one era phase bit on top of the phases the game gives. Spawns that every era shares stay in phase 1; a spawn that belongs to some eras only has just those era bits (ipp_zzz_eras.sql).
// With IndividualProgression.Tofu.Eras.Enable = 0 everyone gets the Wrath bit, which is the 3.3.5a world.
#include "AllSpellScript.h"
#include "Chat.h"
#include "Creature.h"
#include "GlobalScript.h"
#include "Group.h"
#include "IndividualProgression.h"
#include "Player.h"
#include "Spell.h"
#include <unordered_map>

namespace
{
    constexpr uint32 ERA_PHASE_SHIFT = 22; // phases 1 << 22 vanilla, 1 << 23 TBC, 1 << 24 Wrath
    constexpr uint32 ERA_PHASE_ALL = 7u << ERA_PHASE_SHIFT;
    constexpr float ERA_IDLE_CAST_RANGE = 60.0f;

    // (creature entry << 32 | spell) -> eras that may cast it (bit 0 vanilla, bit 1 TBC, bit 2 Wrath); written at startup only.
    std::unordered_map<uint64, uint8> eraSpells;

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

    // The player whose era decides what a creature does: its opponent, or the nearest player while it is idle.
    Player* EraWitness(Creature* creature)
    {
        if (Unit* victim = creature->GetVictim())
            return victim->GetCharmerOrOwnerPlayerOrPlayerItself();
        return creature->SelectNearestPlayer(ERA_IDLE_CAST_RANGE);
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

    uint32 const eraBit = 1u << (ERA_PHASE_SHIFT + GetEra(player));
    if ((player->GetPhaseMask() & ERA_PHASE_ALL) == eraBit)
        return;

    uint32 phase = player->GetPhaseByAuras();
    if (!phase)
        phase = PHASEMASK_NORMAL;

    player->SetPhaseMask(phase | eraBit, true);
    player->m_last_notify_position.Relocate(-5000.0f, -5000.0f, -5000.0f); // as the core's phase auras do, so everything around is looked at again
}

class IndividualProgressionEras_GlobalScript : public GlobalScript
{
public:
    IndividualProgressionEras_GlobalScript() : GlobalScript("IndividualProgressionEras_GlobalScript", { GLOBALHOOK_ON_BEFORE_WORLDOBJECT_SET_PHASEMASK }) { }

    // Every phase change of a player, pet, or summon keeps the owner's era bit, so quest phases add to the era instead of replacing it.
    void OnBeforeWorldObjectSetPhaseMask(WorldObject const* object, uint32& /*oldPhaseMask*/, uint32& newPhaseMask, bool& /*useCombinedPhases*/, bool& /*update*/) override
    {
        if (newPhaseMask == uint32(PHASEMASK_ANYWHERE))
            return;

        Player const* player = object->ToPlayer();
        if (!player)
        {
            // Creatures being created are not in the world yet and take their creator's phase, which already holds the bit.
            Unit const* unit = object->ToUnit();
            if (!unit || !unit->IsInWorld() || !unit->GetCharmerOrOwnerGUID().IsPlayer())
                return;
            player = unit->GetCharmerOrOwnerPlayerOrPlayerItself();
            if (!player)
                return;
        }

        newPhaseMask = (newPhaseMask & ~ERA_PHASE_ALL) | (1u << (ERA_PHASE_SHIFT + sIndividualProgression->GetEra(player)));
    }
};

class IndividualProgressionEras_AllSpellScript : public AllSpellScript
{
public:
    IndividualProgressionEras_AllSpellScript() : AllSpellScript("IndividualProgressionEras_AllSpellScript", { ALLSPELLHOOK_ON_SPELL_CHECK_CAST }) { }

    // A mob both eras share fights with the abilities of its opponent's era.
    void OnSpellCheckCast(Spell* spell, bool /*strict*/, SpellCastResult& result) override
    {
        if (result != SPELL_CAST_OK || eraSpells.empty())
            return;

        WorldObject* caster = spell->GetCaster();
        Creature* creature = caster ? caster->ToCreature() : nullptr;
        if (!creature || creature->IsPet())
            return;

        auto const itr = eraSpells.find((uint64(creature->GetEntry()) << 32) | spell->GetSpellInfo()->Id);
        if (itr == eraSpells.end())
            return;

        if (!(itr->second & (1u << sIndividualProgression->GetEra(EraWitness(creature)))))
            result = SPELL_FAILED_DONT_REPORT;
    }
};

class IndividualProgressionEras_WorldScript : public WorldScript
{
public:
    IndividualProgressionEras_WorldScript() : WorldScript("IndividualProgressionEras_WorldScript", { WORLDHOOK_ON_STARTUP }) { }

    void OnStartup() override
    {
        eraSpells.clear();
        if (QueryResult result = WorldDatabase.Query("SELECT entry, spell, eras FROM ipp_era_spells"))
        {
            do
            {
                Field* fields = result->Fetch();
                eraSpells[(uint64(fields[0].Get<uint32>()) << 32) | fields[1].Get<uint32>()] = fields[2].Get<uint8>();
            } while (result->NextRow());
        }
        LOG_INFO("module", "Individual Progression eras: {}, {} era abilities", sIndividualProgression->tofuEras ? "on" : "off (everyone in Wrath)", eraSpells.size());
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
        if (!sIndividualProgression->tofuEras || !group)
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
    new IndividualProgressionEras_AllSpellScript();
    new IndividualProgressionEras_WorldScript();
    new IndividualProgressionEras_PlayerScript();
    new IndividualProgressionEras_GroupScript();
}

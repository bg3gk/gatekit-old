# Бойцы и составы для изучения тактики

Справочные таблицы из fighters-catalog сохранены на языке исследования. Они помогают интерпретировать [выбор штатного ИИ](ai-engine.md). Здесь собраны архетипы, шаблоны по ролям, спутники, наёмники, пять больших составов и малый контрольный состав. Это проектные сценарии, бои этими составами не подтверждены.

Штатная постановка задавала общий шаблон врага, с возможностью заменить первого участника заклинателем. Предлагалось задать количество бойцов каждого шаблона, уровни, союзную сторону и несколько дистанций или колец расстановки. В подсчёт состава не включены существа, которых могут призвать по ходу боя. У спутника важен идентификатор существующего глобального персонажа. Копия его шаблона даст другого участника.

## Данные и предположения
- **From the index:** template names and UUIDs, parent chains, the `Stats`, `Archetype`,
  `LevelOverride`, `Equipment` and `SkillList/Skill.Skill` attributes of root templates
  (`*/RootTemplates/_merged.lsx`, resolved up `ParentTemplateId`), HP (`Vitality`) and AC (`Armor`)
  of the character stats (resolved up `using`, non-Honour files), the archetype file texts
  (`Public/Gustav/AI/Archetypes/*.txt`), faction UUIDs, Osiris signatures (`osiris_functions`).
- **Inferred:** the one-line descriptions of what an archetype "does" are my reading of its
  multipliers. Nothing here was spawned. Levels: `T` = the template's own `LevelOverride`;
  `p` = levels seen on placed copies in the game's levels; `-` = none set (stats say Level 1;
  set it yourself). HP is the stats value at the stats' own level; the Honour-mode file raises
  some (Goblin_Caster 13 -> 16).
- **Trap:** a root template is not the placed NPC. Placed characters often carry other stats,
  spells and archetypes (placed `Goblins_Male_Devout` = `healer_ranged`, its root = `goblin_mage`).
  Generic `Humans_*_Guard_*`, `Tieflings_*_Guard_*`, `Dwarves_*_Duergar_Guard_*` and
  `Undead_Skeleton_*` roots have **no SkillList**: weapon attacks and common actions only;
  `Humans_Male_Guard_Caster` is an 8 HP dummy with a staff and no spells.

## 1. Archetypes that matter in combat

Base (`base.txt`): hit-chance "stupidity" 1.0, avoids opportunity attacks (`ENABLE_MOVEMENT_AVOID_AOO 1`),
`MULTIPLIER_TARGET_HEALTH_BIAS 0` (no vanilla archetype here focuses low HP by health bias; the
"smart" ones value kills more). Effective stupidity in brackets (lower = reads the odds better).

| Archetype | USING | What it does (from its multipliers) |
|---|---|---|
| `melee` | (base) | Average humanoid: closes in, ends near enemies, picks up weapons (1.0), ignores high ground. [0.85] |
| `melee_smart` | melee | Melee that weighs hit odds, +0.2 kill value, breaks concentration (0.3), shoves off ledges (+0.25). [0.70] |
| `melee_stupid` | melee | Melee that ignores real hit odds, does not value kills or items. [1.0] |
| `melee_large` | melee | Big body: keeps 3.5-7 m fallback distance (room to move). |
| `melee_magic` / `_smart` | melee / melee_magic | Melee that self-buffs (BOOST_SELF 1.2); smart: buffs first turn (2.25), controls/blinds. |
| `ranged` | (base) | Keeps distance (ENDPOS_ENEMIES_NEARBY -0.5, falls back to 10 m), seeks high ground, buffs on the first action. [0.85] |
| `ranged_smart` | ranged | Ranged + the "smart" set (kills, concentration, ledges). [0.70] |
| `ranged_stupid` | ranged | Ranged that walks through opportunity attacks, ignores height and odds. [1.0] |
| `mage` | ranged | Caster at range; values control (1.15), buffs, enemy debuffs; picks up no ranged weapons. [0.85] |
| `mage_smart` | mage | Mage + kills +0.2, breaks concentration, pushes off ledges. [0.70] |
| `rogue` | melee | Melee that does not care about flanking or crowding; values weapon-damage buffs. |
| `healer_ranged` | ranged | Heals allies (HEAL_ALLY 1.05, MAX_HEAL 0.65), buffs allies (1.25), revives downed allies (RESURRECT 5, ALLY_DOWNED 1.25); deals slightly less damage (0.95). |
| `healer_melee` | melee | Same healer set, standing in melee; buffs allies 1.35. |
| `beast` | melee | Animal: kills and summons valued as anything else, no items, no auras, jumps from 6.5 m, ignores flanks. [1.0] |
| `beast_ranged` | ranged | Ranged animal (spitters), same simplifications. [1.0] |
| `zombie` | melee | Walks through AoO and bad surfaces, ignores everything clever. [1.0] |
| `goblin_melee` / `goblin_ranged` / `goblin_mage` | melee / ranged / mage | +0.15 stupidity [1.0], summons less targeted (0.9); ranged rarely buys AoO immunity; mage values action-resource boosts and enemy debuffs (1.3). |
| `goblin_sapper` | goblin_melee | Suicide bomber: KILL 6.0, DAMAGE 3.0, ignores surfaces, DESTROY_INTERESTING_ITEM 18. |
| `gnoll_melee` / `gnoll_ranger` | melee / ranged | Bloodthirsty: KILL 1.5, DAMAGE 1.5, prefers unengaged targets less strongly; ranger retreats to 10 m. |
| `harpy_melee` / `harpy_ranged` | melee / ranged | KILL 1.15, near-ignores unpreferred targets (0.1); ranged stays in AI-hint areas. |
| `imp_melee` / `imp_ranged` | melee / ranged | Strongly follows preferred-target tags (4.0); ranged stays out of reach. |
| `ogre_melee` / `minotaur` | melee_large / ogre_melee | Brute; minotaur prefers tagged targets (3.0). |
| `mindflayer` | ranged_smart | Keeps 12 m, avoids ending near enemies, very low stupidity, guards its concentration (+2). |
| `spider_phase` | beast_ranged | Damage 1.2, does not care about height or AI hints (teleports). |
| `myconid_ranged` | ranged | Spore caster: control/blind, walks through AoO. |

## 2. Creature templates (Act 1 first; P = prologue, A3 = Act 3)

Columns: template (root UUID) | lvl | archetype | notable actions (`SkillList`) | HP/AC.

**Melee**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Goblins_Male_Melee | 2db928f2-f1c5-4b5a-8751-168f9f292249 | T1 | goblin_melee | scimitar, Projectile_StoneThrow | 9/12 |
| Goblins_Female_Melee_Tier2 | c9e5bbd8-0857-4161-a9ff-80fd1ba2c8f1 | T2 | goblin_melee | greataxe, StoneThrow | 15/12 |
| Bugbears_Male | 3065382b-a148-4294-b1e9-1a34875db3ba | T3 | goblin_melee | morningstar, Projectile_Javelin_Bugbear | 27/12 |
| Gnoll_Fighter | b0240bb6-0a67-4453-8b58-777cb5fa047e | - | melee | spear, Target_Bite_Gnoll, Shout_SuddenRush_Gnoll, Target_Shove_Gnoll | 22/11 |
| Gnoll_FleshGnawer | 129faf79-e752-4886-95d1-9f1746fe200d | - | melee | Target_BloodFest_Gnoll, Target_Multiattack_Gnoll | 22/13 |
| Humans_Male_Guard_Melee | d3b7cade-c52e-47dc-816d-067c00d08f37 | p1-8 | melee | longsword+shield only | 24/10 |
| Tieflings_Male_Asmodeus_Guard_Melee | 80fa035d-5248-45c3-a9c2-1c74749833dc | p1-9 | base(!) | weapon only | 24/10 |
| Dwarves_Male_Duergar_Guard_Melee | 85712660-4f7a-46cf-b54f-9f39baf8070c | - | melee | weapon only | 34/10 |
| Githyanki_Male_Warrior | 814b1e10-eafc-4739-9b17-7a8a4e99be9f | T5 | melee | greatsword, Target_Jump_Githyanki, Target_DisarmingAttack_NPC, Shout_SecondWind | 41/10 |
| Githyanki_Male_Gish | a04825f0-869c-44bf-8ac6-a8fb6c0feb0c | T5 | melee_smart | MistyStep, ShockingGrasp, BurningHands, HoldPerson | 53/10 |
| AnimatedArmor | 2facfc7e-5fe9-4a8d-9fec-dcb5ce6c5ebf | T4 | melee_stupid | slam | 33/18 |
| Redcap_A | c27dd409-9c26-458b-a845-03a8de78e330 | p4-5 | melee | sickle, Target_IronboundPursuit_RedCap, jump | 45/13 |
| Undead_Ghast (A2-ish) | 4863708b-59b7-4ae3-b82f-614bd71caa7b | T6 | melee | Shout_Stench_Ghast, Target_Claws_Ghast | 53/10 |
| Humans_Male_Cultist_Bhaal_Reaper (A3) | 2745bece-b5f0-4d22-920f-c0decdcf5a18 | T5 | melee | Shout_Shroud_Self | 45/10 |
| Humans_Male_Cultist_Bhaal_NightBlade (A3) | 48d58355-4c5d-446b-a775-d231f712d003 | T3 | rogue | two daggers | 28/10 |

**Ranged**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Goblins_Male_Ranger | bdf828ab-4335-4626-b159-312b67397011 | T1 | goblin_ranged | shortbow, Shout_Disengage_Goblin | 7/11 |
| Goblins_Female_Ranger_Tier2 | 28eb9dbc-af0e-4272-b921-67363eeafede | T2 | goblin_ranged | Projectile_EnsnaringStrike, summons a worg (Target_RangersCompanion_Worg_NPC) | 12/11 |
| Gnoll_Ranger | 5c239de6-e94e-4319-bed7-c8e338b1483d | - | ranged | bow, Projectile_Multiattack_Gnoll_Flind_Ranged | 22/11 |
| Humans_Male_Guard_Ranger | d69a8013-83f5-43fc-a2d9-6946016b0d4c | p5-11 | ranged | longbow only | 15/10 |
| Tieflings_Male_Asmodeus_Guard_Ranger | eb7dcd02-4507-49b7-8d53-44bceae7e24d | - | ranged | bow only | 20/10 |
| Dwarves_Male_Duergar_Guard_Ranger | 63551b36-2bee-4131-a5db-7c9e0e38a00e | p5 | ranged | weapon only | 28/10 |
| Githyanki_Male_Raider | be97477c-a045-4d43-b084-b9727d73832b | T5 | ranged | heavy crossbow, MistyStep, TripAttack, Rally | 32/10 |
| Undead_Skeleton_Ranger | 4f45e5ab-b93c-4afd-8a21-9c87d653d4b8 | - | base | longbow only | 12/8 |
| Monstrosity_Harpy_Ranger | 76df1408-d776-40b1-837f-0dfe4a4d2886 | - | base | Projectile_StoneThrow_Harpy, jump | 24/11 |
| Humans_Female_CountingHouseGuard_Ranged (A3) | 403e4025-2365-42a5-b561-c71b40ece631 | T9 | ranged | weapon only | 76/10 |

**Casters**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Goblins_Female_Caster | 9e9000e1-c4cf-42cf-8f5c-60e4cda2bca5 | T2 | goblin_mage | Projectile_RayOfSickness, Projectile_AcidSplash_Goblin | 13/10 |
| Goblins_Female_Warlock | 86a111c2-95a0-4138-9270-824ef2895e28 | T2 | goblin_mage | EldritchBlast, Hex, ArmorOfAgathys | 13/10 |
| Hobgoblins_Male_Devastator | 52540830-11e2-4f7a-9647-f2b84aa3d7d7 | T5 | mage | ChromaticOrb (fire), FireBolt | 45/10 |
| Redcap_Caster_A | 1f18c106-1686-4bf0-b1eb-d5acc83d6e79 | T4 | mage | BloodLust, OpenWounds, HoldPerson | 27/11 |
| Myconid_Slender_Black (Underdark) | 86e4ef7c-9ad0-42c5-a868-0ed52f627013 | - | myconid_ranged | BlackSporeCloud, HallucinationSpores | 38/12 |
| Githyanki_Male_Gishra_Caster | 5cbeda78-32f3-43e9-b120-9189afc3db28 | T9 | mage | Fireball_Monk, HoldPerson_Monk, Thunderwave_Monk | 68/10 |
| MindFlayer_Caster (P) | 10e9dc14-b26c-4ec3-a628-8f31e1a031e3 | T8 | mage_smart | MindBlast, DominatePerson, MagicMissile, CounterSpell, Shield | 55/14 |
| Humans_Male_Cultist_Bhaal_Invoker (A3) | 4d62cd88-0fea-4ab4-a679-5290cdd5824d | T9 | mage | RayOfFrost, IceKnife, Slow, CloudOfDaggers | 56/10 |
| Sharran_Cultist_Human_Male_Caster_A (A3) | afd7e198-b871-4825-8250-1cbb84f08791 | T7 | mage | ChillTouch, Darkness, ShadowStep | 74/10 |

**Healers**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Goblins_Male_Devout | 19aafe06-624c-4dd4-9480-60a359fb9c50 | T2 | goblin_mage (placed: healer_ranged) | SacredFlame, CureWounds, Bless | 14/12 |
| Dwarves_Male_Duergar_Cleric | 69219e9c-53de-4704-9f63-415204778517 | - | healer_melee | CureWounds, SacredFlame, GuidingBolt, javelin | 20/- |
| QUEST_MOO_Duergar_Male_AbsoluteGuard_Caster_Weak | 370d2f1f-a98d-4559-bc95-29acff4b78a6 | T4 | healer_ranged | Bless, SacredFlame, CureWounds, crossbow | 27/- |
| Humans_Female_FlamingFist_Cleric (A3) | 2774a43e-db7a-49d4-90b2-e07097b0b531 | T10 | melee_magic_smart | CureWounds_Mass, CrusadersMantle, Command, Aid | 8(!)/10 |

**Beasts**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Wolf | 41da0eff-b533-43cc-a014-218f7d23fa11 | p1-2 | beast | Target_Bite_Wolf | 11/11 |
| Worg_A | d011a942-cb4c-4e25-b829-31c460631525 | T2 | beast | bite | 26/12 |
| Wolf_Dire | 67f39af3-b9ea-4e95-8237-7aa4f6bd7cef | - | beast | Target_Bite_Wolf_Dire | 37/12 |
| Hyena_A | 045f416c-7c67-413d-a06f-2c2fdbb282a8 | T1 | beast | Target_Bite_Hyena | 12/11 |
| BOAR_A | b9186958-8507-4076-ade5-0a3b43763997 | - | beast | Tusk, Rush_Boar | 11/11 |
| Bear | b2754d31-198e-4ae6-87ec-5399a3669639 | - | beast | claws | 19/11 |
| SPIDER_Giant_B | 8ed12d53-90aa-4df0-a027-a7b4a022714c | - | base | bite (poison), jump | 32/11 |
| SPIDER_Phaser | 5acff443-0e4f-4d26-ae1c-deb640d2f729 | p3 | ranged | bite, ToxicSpit, EtherealJaunt, Web | 24/11 |
| Monstrosity_Harpy_Melee | 23afc715-400d-4076-b58e-592381d8d364 | - | base | Claws_Harpy, jump | 24/11 |
| Ettercap_A | 4869380a-7faa-4bea-bb5c-affb85c71016 | p3 | melee | Web, Multiattack, claws | 44/11 |
| Intellect_Devourer (P) | 5620024c-5d1b-477d-ace8-43e2275f6158 | T1 | beast | claws, jump, SynapticDischarge | 21/10 |
| Owlbear | 6cd57ec0-7f04-452c-8fb9-31cae384b916 | - | base | (none in root) | 59/12 |

**Swarm (cheap, many bodies)**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Spider_Tiny | 3c88c158-eebe-4e8a-bc20-e0c4ae336163 | p1 | beast | Bite_TinySpider, jump | 6/10 |
| RAT_B | e8eadcb6-8a67-4e7e-b3c0-912bb427f7f3 | T1 | base | Bite_Rat_Combatant | 1/10 |
| Imp_Weak (P) | 836eb759-4663-4aad-b02b-f46513e31e97 | T1 | imp_melee | Claws_Imp | 6/8 |
| Imp (P) | feb1d610-4644-4dd0-8432-6e6a7be130d5 | T1 | base | Claws_Imp | 10/10 |
| MEPHIT_Mud_A | f765566e-3f98-457b-9048-59bdcc66f51d | p3-4 | ranged | MudFling, **Target_Summon_MudMephit** (adds bodies), MudBreath | 14/10 |
| MEPHIT_Magma_A | 334e9419-5027-4e67-88f8-c41c8adffa98 | T3 | beast | FireBreath, HeatMetal, claws | 12/10 |
| Undead_Skeleton_Melee | 145fc868-9353-4ef1-8a1d-419fe96533fb | p1 | base | shortsword only | 14/11 |

**Boss-ish**
| Template | UUID | lvl | Archetype | Actions | HP/AC |
|---|---|---|---|---|---|
| Goblins_Male_Boss | b0f372f0-f74f-4c00-84e6-34ba09117578 | T3 | goblin_melee | scimitar+shield, Shout_GoblinWarcry | 21/12 |
| Ogres_Male_A | cfef7d2e-39f1-41c3-8b76-05d47b73fc16 | T4 | ogre_melee | Slam, Javelin_Ogre, Shove_Ogre | 59/11 |
| Gnoll_Flind | 406bdfdb-6063-448e-81cf-4b9ca76bcab3 | p5 | melee | Flail Paralysis/Pain/Madness, Shove | 85/14 |
| Minotaur (Underdark) | 867c3061-624e-4b02-babb-a23e743fb5d3 | - | minotaur | Gore, Charge, Reckless, jump | 84/14 |
| Phase_Spider_Queen | 6047fffd-f7d3-4956-8b7a-ef82c08f8867 | p5 | base | bite, EtherealJaunt | 125/12 |
| Bulette | 0ea356fc-7a6f-4c60-8017-86349e2777ab | p5 | base | Jump, ToxicSpit, Bite, Burrow | 125/17 |
| HookHorror_A (Underdark) | bfe9ad10-c5f7-4a08-a2af-acefb296ffcc | T4 | hookhorror | Hook, Multiattack, Jump, Dash | 75/15 |
| Githyanki_Male_Gish_Strong | 73813152-927c-42c3-b3d9-b19ff041dc13 | T9 | melee_smart | Gish set + Counterspell, AstralStep | 85/10 |
| Hag_Green_Act1Hag | d4edf374-6efe-463f-8899-889db26dee4e | p5 | hag_green | (story-scripted; root has none) | 112/15 |
| Mindflayer (P) | 23ac81c1-597e-41c3-8c3c-6688ca399be1 | T8 | mindflayer | Tentacles, MindBlast, ExtractBrain | 71/14 |
| Undead_Skeleton_Giant_Myrkul (A3) | f05367f6-78f2-4631-996e-7e21912bbb78 | T6 | deathShepherd | **RiseUndead** (adds bodies), ClawsOfTheGrave | 42/10 |
| Cambion_Male_PlanarAlly | 6708ae4b-8dcf-4812-bdba-fd5fe1c343f6 | T10 | base | Fly, FireRay, DrainingKiss, FiendishCharm | 82/10 |

## 3. Companion candidates for tests

Origin characters exist as unique globals (`S_Player_*`); spawning a second copy of an `ORIGIN_*`
root is possible but gives a duplicate, not the companion. Class from the stats name; stats level
is 1 for all (Karlach's `POC_Player_Barbarian` says 3); real level comes from the party's progression.

| Global (use this) | Root template | Stats | Class | What it brings to a test |
|---|---|---|---|---|
| S_Player_ShadowHeart 3ed74f06-3c60-42dc-83f6-f034cb47c679 | ORIGIN_Shadowheart 2ac51f22-e357-4639-b81d-022d462c8c6a | POC_Player_Cleric | Cleric | healer + buffs + concentration (Bless), reactions |
| S_Player_Gale ad9af97d-75da-406a-ae13-7071c563f604 | ORIGIN_Gale 7d427a86-81f0-418d-a32a-3b5676c86bfa | POC_Player_Wizard | Wizard | many spells, AoE, Shield/Counterspell reactions |
| S_Player_Laezel 58a69333-40bf-8358-1d17-fff240d7fb12 | ORIGIN_Laezel 3a0351bd-0b2f-4fbf-84a6-30ad80bb3100 | POC_Player_Fighter | Fighter | plain melee, Second Wind/Action Surge |
| S_Player_Astarion c7c13742-bacd-460a-8f65-f864fe41f255 | ORIGIN_Astarion 5614c25e-0213-479f-864c-e95895adb30f | Origin_Astarion | Rogue | stealth, sneak attack, bonus-action Dash/Hide |
| S_Player_Wyll c774d764-4a17-48dc-b470-32ace9ce447d | ORIGIN_Wyll 159cdf9e-6665-4450-9375-8494e233b0e4 | POC_Player_Warlock | Warlock | ranged cantrip spam, short-rest slots |
| S_Player_Karlach 2c76687d-93a2-477b-8b18-8a14b549304c | ORIGIN_Karlach 3ab0a797-0904-47cb-955d-cdc3ec32409c | POC_Player_Barbarian | Barbarian | Rage, big HP, simple melee |
| S_Player_Minsc / S_Player_Jaheira (A3) | ORIGIN_Minsc 9d5f838a-... / HalfElves_Female_High_Jaheira 7c7e6552-... | Origin_Minsc (100 HP) / HAV_Jaheira (64 HP) | Ranger / Druid | late-game, many actions; Jaheira: wild shape |

Hirelings (globals in level `SYS_Hirelings`; the game hires them with `PROC_Hirelings_Hire(hireling, avatar)`):
Cleric `S_GLO_Hirelings_Cleric` 12e541ac-1eb3-4b8c-a8b8-95263e30b217 (root 4b0a059b-..., HeroElfMale) -
healer; Wizard 2c8c93f0-898b-42d6-b2ca-cf4922852632 (gnome) - caster; Fighter d61d12ad-dc80-4805-8c6e-fb876da196cd -
melee; Paladin 244e782b-a99c-444a-bd8d-d356c26c2902 - melee + heals; Druid 49f522f8-9ac9-431e-ab39-a45e38e222c2;
Bard 4d3c9cb3-ca34-46ba-9c81-44081270bfde; Rogue e4818484-7ee4-466b-82b3-60bbd7b2ff8f; Ranger
0488a406-402c-4bd1-ba38-63b28c112d8d; Sorcerer 097aa418-eda5-47f9-867f-29a4339be03e; Warlock
ee3f1f8d-f2d1-43f2-aba0-72cacafce03c; Monk 0b149cab-4438-467a-953d-8697535b953d; Barbarian 7bed07ee-d1db-498d-bbfd-600ddf04676e.
AI-run allies (not party members): spawn an NPC from section 2 and give it the party's side (section 5).

## 4. Ready fight sets

UUIDs are the roots above (short form = first block; full UUIDs in section 2). `x N` = count.
Counts include no summons: sets with MEPHIT_Mud / Ranger_Tier2 / Myrkul giant grow during the fight.

**A. Goblin raid (18, Act 1 level 1-3):** Goblins_Male_Melee 2db928f2 x5, Goblins_Female_Melee_Tier2
c9e5bbd8 x2, Goblins_Male_Ranger bdf828ab x4, Goblins_Female_Ranger_Tier2 28eb9dbc x2 (+worgs),
Goblins_Female_Caster 9e9000e1 x2, Goblins_Male_Devout 19aafe06 x1, Goblins_Male_Boss b0f372f0 x1,
Worg_A d011a942 x1.

**B. Gnoll warband (16):** Gnoll_Fighter b0240bb6 x5, Gnoll_Ranger 5c239de6 x4, Gnoll_FleshGnawer
129faf79 x2, Hyena_A 045f416c x4, Gnoll_Flind 406bdfdb x1.

**C. Gith patrol and duergar (15, level 5):** Githyanki_Male_Warrior 814b1e10 x3, Githyanki_Male_Raider
be97477c x3, Githyanki_Male_Gish a04825f0 x2, Dwarves_Male_Duergar_Guard_Melee 85712660 x3,
Dwarves_Male_Duergar_Guard_Ranger 63551b36 x2, Dwarves_Male_Duergar_Cleric 69219e9c x2.

**D. Beasts and swarm (20):** Spider_Tiny 3c88c158 x6, SPIDER_Giant_B 8ed12d53 x2, SPIDER_Phaser
5acff443 x2, Wolf 41da0eff x4, Wolf_Dire 67f39af3 x1, Monstrosity_Harpy_Melee 23afc715 x2,
Monstrosity_Harpy_Ranger 76df1408 x2, Ettercap_A 4869380a x1.

**E. Every role at once (20):** Humans_Male_Guard_Melee d3b7cade x3, Humans_Male_Guard_Ranger d69a8013
x3, Goblins_Female_Caster 9e9000e1 x2, Goblins_Female_Warlock 86a111c2 x1, Redcap_Caster_A 1f18c106 x1,
QUEST_MOO_Duergar_..._Caster_Weak 370d2f1f x1 (healer_ranged), Goblins_Male_Devout 19aafe06 x1,
Imp_Weak 836eb759 x4, MEPHIT_Mud_A f765566e x2, Intellect_Devourer 5620024c x1, Ogres_Male_A cfef7d2e x1.

**Small (3):** Goblins_Male_Melee 2db928f2 x1 (melee, 9 HP), Goblins_Male_Ranger bdf828ab x1 (ranged,
7 HP), Goblins_Female_Caster 9e9000e1 x1 (caster, 13 HP) - one of each archetype family, all goblin_*.

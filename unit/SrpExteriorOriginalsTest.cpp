#include "SrpOriginalLifecycle.h"
#include "TestUtils.hpp"
#include "database_drivers/FileDatabase.h"
#include "save_storages/AsyncSaveStorage.h"
#include <filesystem>
#include <unistd.h>
PartOne& GetPartOne();
// SRP 30/11: srpExteriorOriginalsV1. Exterior original ACHRs on an explicit
// list load although the plugin keeps spawnInExterior=false, count in the
// configured admission bucket, unload when nobody is near, respawn with the
// configured delay, and (deathToListeners) send death to every listener.
namespace {
constexpr uint32_t listed = 0x846ea;   // EncMammothTamed, Tamriel, no script
constexpr uint32_t unlisted = 0x846eb; // same camp, same base, not listed
constexpr uint32_t interior = 0x9cbc9; // interior ACHR (client catalog)
nlohmann::json Admission(uint32_t total = 4)
{
  return { { "schemaVersion", 1 },
           { "enabled", true },
           { "limits",
             { { "total", total },
               { "fauna", 2 },
               { "other", 2 },
               { "perRegion", 4 } } },
           { "sources", nlohmann::json::array() },
           { "faunaBases", nlohmann::json::array() } };
}
nlohmann::json Exterior(nlohmann::json refs = { "846ea:Skyrim.esm" })
{
  return { { "schemaVersion", 1 },     { "enabled", true },
           { "category", "fauna" },    { "respawnSeconds", 600 },
           { "deathToListeners", true }, { "references", refs } };
}
void Rules(WorldState& w)
{
  w.npcSettings["Skyrim.esm"].spawnInInterior = true;
  w.npcSettings["Skyrim.esm"].spawnInExterior = false;
  w.npcEnabled = true;
}
void Storage(WorldState& w)
{
  static int serial = 0;
  auto dir = std::filesystem::temp_directory_path() /
    ("srp-exterior-" + std::to_string(getpid()) + "-" +
     std::to_string(++serial));
  std::filesystem::create_directories(dir);
  using S = Viet::AsyncSaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>;
  w.AttachSaveStorage(std::make_shared<S>(std::make_shared<FileDatabase>(
    dir.string(), std::make_shared<spdlog::logger>("exterior-test"), true)));
}
size_t DeathMessagesTo(PartOne& p, Networking::UserId user)
{
  size_t n = 0;
  for (auto& m : p.Messages())
    if (m.userId == user &&
        dynamic_cast<DeathStateContainerMessage*>(m.message.get()))
      ++n;
  return n;
}
}

TEST_CASE("SRP 30/11 exterior list configuration is closed and fail-fast",
          "[srp-r386][espm]")
{
  auto& w = GetPartOne().worldState;
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(Exterior()),
                      "SRP_EXTERIOR_ORIGINALS_ADMISSION_REQUIRED");
  w.ConfigureSrpNpcAdmission(Admission());
  REQUIRE_NOTHROW(w.ConfigureSrpExteriorOriginals(Exterior()));
  REQUIRE(w.IsSrpExteriorOriginal(listed));
  REQUIRE_FALSE(w.IsSrpExteriorOriginal(unlisted));
  REQUIRE(w.SrpExteriorOriginalRespawnSeconds(listed) == 600.f);
  REQUIRE_FALSE(w.SrpExteriorOriginalRespawnSeconds(unlisted));
  REQUIRE(w.SrpNpcDeathToListeners());
  REQUIRE(w.InspectSrpNpcAdmission().at("exteriorOriginalsListed") == 1);

  auto with = [](const char* key, nlohmann::json value) {
    auto c = Exterior();
    c[key] = value;
    return c;
  };
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(with("extra", 1)),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  auto missing = Exterior();
  missing.erase("deathToListeners");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(missing),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(with("category", "boss")),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(with("respawnSeconds", 1)),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(with("respawnSeconds", -600)),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(with("respawnSeconds", 1.5)),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  // A parsed settings file yields an unsigned number; both forms are valid.
  REQUIRE_NOTHROW(w.ConfigureSrpExteriorOriginals(
    with("respawnSeconds", nlohmann::json::parse("600"))));
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(with("schemaVersion", 2)),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");
  // SRP 01/12 (E2): interior refs are accepted.
  REQUIRE_NOTHROW(
    w.ConfigureSrpExteriorOriginals(Exterior({ "9cbc9:Skyrim.esm" })));
  REQUIRE(w.IsSrpExteriorOriginal(interior));
  REQUIRE_THROWS_WITH(
    w.ConfigureSrpExteriorOriginals(Exterior({ "829b3:Skyrim.esm" })),
    "SRP_EXTERIOR_ORIGINALS_ACHR_REQUIRED");
  REQUIRE_THROWS_WITH(
    w.ConfigureSrpExteriorOriginals(Exterior({ "zz:Skyrim.esm" })),
    "SRP_EXTERIOR_ORIGINALS_DESCRIPTOR_INVALID");
  REQUIRE_THROWS_WITH(
    w.ConfigureSrpExteriorOriginals(Exterior({ "846ea:Nope.esp" })),
    "SRP_EXTERIOR_ORIGINALS_PLUGIN_NOT_LOADED");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(Exterior(
                        { "846ea:Skyrim.esm", "846ea:Skyrim.esm" })),
                      "SRP_EXTERIOR_ORIGINALS_DUPLICATE");
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(Exterior({ 5 })),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_INVALID");

  // A plugin that is an admission source cannot also feed the list.
  auto sourced = Admission();
  sourced["sources"] = { { { "plugin", "Skyrim.esm" },
                           { "category", "fauna" },
                           { "references", nlohmann::json::array() } } };
  w.ConfigureSrpNpcAdmission(sourced);
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(Exterior()),
                      "SRP_EXTERIOR_ORIGINALS_PLUGIN_IS_ADMISSION_SOURCE");

  // Disabled = nothing listed, no death broadcast (old behaviour).
  w.ConfigureSrpNpcAdmission(Admission());
  auto off = Exterior();
  off["enabled"] = false;
  REQUIRE_NOTHROW(w.ConfigureSrpExteriorOriginals(off));
  REQUIRE_FALSE(w.IsSrpExteriorOriginal(listed));
  REQUIRE_FALSE(w.SrpNpcDeathToListeners());

  // Late configuration is refused.
  w.ConfigureSrpExteriorOriginals(Exterior());
  Rules(w);
  REQUIRE(w.LookupFormById(listed));
  REQUIRE_THROWS_WITH(w.ConfigureSrpExteriorOriginals(Exterior()),
                      "SRP_EXTERIOR_ORIGINALS_CONFIG_BEFORE_LOAD_REQUIRED");
  w.npcEnabled = false;
}

TEST_CASE("SRP 30/11 only listed exterior originals load, in the list bucket",
          "[srp-r386][espm]")
{
  SECTION("without the list the exterior rule is unchanged")
  {
    auto& w = GetPartOne().worldState;
    w.ConfigureSrpNpcAdmission(Admission());
    Rules(w);
    REQUIRE_FALSE(w.LookupFormById(listed));
    REQUIRE_FALSE(w.LookupFormById(unlisted));
    REQUIRE(w.InspectSrpNpcAdmission().at("total") == 0);
    w.npcEnabled = false;
  }
  SECTION("with the list")
  {
    auto& w = GetPartOne().worldState;
    w.ConfigureSrpNpcAdmission(Admission());
    w.ConfigureSrpExteriorOriginals(Exterior());
    Rules(w);
    REQUIRE_FALSE(w.LookupFormById(unlisted));
    auto& mammoth = w.GetFormAt<MpActor>(listed);
    REQUIRE_FALSE(mammoth.IsDisabled());
    // The base is not in faunaBases: only the list puts it in "fauna".
    REQUIRE(w.InspectSrpNpcAdmission().at("fauna") == 1);
    REQUIRE(w.InspectSrpNpcAdmission().at("other") == 0);
    REQUIRE_FALSE(w.IsSrpOriginalControlled(listed));
    REQUIRE_FALSE(SrpOriginalLifecycle::Managed(mammoth));
    // A dynamic actor of the same base keeps the old classification.
    w.npcEnabled = false;
    w.AddForm(std::make_unique<MpActor>(
                LocationalData{ { 0, 0, 0 }, { 0, 0, 0 }, FormDesc::Tamriel() },
                FormCallbacks::DoNothing(), mammoth.GetBaseId()),
              0xff000020);
    REQUIRE(w.InspectSrpNpcAdmission().at("fauna") == 1);
    REQUIRE(w.InspectSrpNpcAdmission().at("other") == 1);
  }
}

TEST_CASE("SRP 01/12 listed interior original moves to the list bucket and "
          "unloads when the cell is empty",
          "[srp-r386][espm]")
{
  constexpr uint32_t sameCell = 0x9cbd3; // same interior cell, not listed
  auto& w = GetPartOne().worldState;
  w.ConfigureSrpNpcAdmission(Admission());
  w.ConfigureSrpNpcLiveUnload({ { "schemaVersion", 1 },
                                { "enabled", true },
                                { "graceMs", uint32_t(0) },
                                { "maxNpcsPerHost", uint32_t(4) } });
  w.ConfigureSrpExteriorOriginals(Exterior({ "9cbc9:Skyrim.esm" }));
  Storage(w);
  Rules(w);
  w.GetFormAt<MpActor>(interior);
  w.GetFormAt<MpActor>(sameCell);
  // The whole cell chunk loads; only the listed ref goes to the list bucket.
  REQUIRE(w.InspectSrpNpcAdmission().at("fauna") == 1);
  const auto other = w.InspectSrpNpcAdmission().at("other").get<int>();
  REQUIRE(other >= 1);
  for (int i = 0; i < 2200 && w.LookupFormByIdNoLoad(interior); ++i) {
    w.Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  REQUIRE_FALSE(w.LookupFormByIdNoLoad(interior));
  REQUIRE(w.LookupFormByIdNoLoad(sameCell)); // unlisted original stays
  REQUIRE(w.InspectSrpNpcAdmission().at("fauna") == 0);
  REQUIRE(w.InspectSrpNpcAdmission().at("other") == other);
  REQUIRE(w.GetFormAt<MpActor>(interior).GetFormId() == interior); // reloads
  w.npcEnabled = false;
}

TEST_CASE("SRP 30/11 listed exterior original unloads alone and reloads",
          "[srp-r386][espm]")
{
  auto& w = GetPartOne().worldState;
  w.ConfigureSrpNpcAdmission(Admission());
  w.ConfigureSrpNpcLiveUnload({ { "schemaVersion", 1 },
                                { "enabled", true },
                                { "graceMs", uint32_t(0) },
                                { "maxNpcsPerHost", uint32_t(4) } });
  w.ConfigureSrpExteriorOriginals(Exterior());
  Storage(w);
  Rules(w);
  w.GetFormAt<MpActor>(listed);
  REQUIRE(w.InspectSrpNpcAdmission().at("total") == 1);
  for (int i = 0; i < 2200 && w.LookupFormByIdNoLoad(listed); ++i) {
    w.Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  REQUIRE_FALSE(w.LookupFormByIdNoLoad(listed));
  REQUIRE(w.InspectSrpNpcAdmission().at("total") == 0);
  REQUIRE(w.InspectSrpNpcAdmission().at("liveUnloads") == 1);
  auto& again = w.GetFormAt<MpActor>(listed);
  REQUIRE_FALSE(again.IsDead());
  REQUIRE(w.InspectSrpNpcAdmission().at("fauna") == 1);
  w.npcEnabled = false;
}

TEST_CASE("SRP 30/11 a dead listed original stays resident and respawns",
          "[srp-r386][espm]")
{
  auto& p = GetPartOne();
  auto& w = p.worldState;
  w.ConfigureSrpNpcAdmission(Admission());
  w.ConfigureSrpNpcLiveUnload({ { "schemaVersion", 1 },
                                { "enabled", true },
                                { "graceMs", uint32_t(0) },
                                { "maxNpcsPerHost", uint32_t(4) } });
  w.ConfigureSrpExteriorOriginals(Exterior());
  Rules(w);
  auto& mammoth = w.GetFormAt<MpActor>(listed);
  mammoth.Kill(nullptr, false);
  REQUIRE(mammoth.IsDead());
  REQUIRE(mammoth.IsRespawning());
  w.TickSrpNpcLiveUnload();
  REQUIRE_FALSE(w.IsSrpNpcSuspending(listed));
  // The respawn returns it to the editor position.
  REQUIRE(mammoth.GetSpawnPoint().pos.x ==
          mammoth.GetEditorLocationalData().pos.x);
  REQUIRE(mammoth.GetSpawnPoint().pos.y ==
          mammoth.GetEditorLocationalData().pos.y);
  w.npcEnabled = false;
}

TEST_CASE("SRP 30/11 a listed original saved dead respawns after load",
          "[srp-r386][espm]")
{
  for (bool isListed : { true, false }) {
    auto& w = GetPartOne().worldState;
    w.ConfigureSrpNpcAdmission(Admission());
    auto cfg = Exterior();
    if (!isListed)
      cfg["references"] = { "846eb:Skyrim.esm" };
    w.ConfigureSrpExteriorOriginals(cfg);
    // Unlisted case: allow the exterior so the old rule (admitted dead NPC
    // stays dead, R38.5) is what is being compared.
    w.npcSettings["Skyrim.esm"].spawnInInterior = true;
    w.npcSettings["Skyrim.esm"].spawnInExterior = !isListed;
    w.npcEnabled = true;
    MpChangeForm image;
    image.recType = MpChangeForm::ACHR;
    image.profileId = -1;
    image.formDesc = FormDesc::FromFormId(listed, w.espmFiles);
    image.baseDesc = FormDesc::FromFormId(
      espm::GetData<espm::ACHR>(listed, &w).baseId, w.espmFiles);
    image.worldOrCellDesc = FormDesc::Tamriel();
    image.position = { -1923, 3608, -6275 };
    image.isDead = true;
    image.actorValues.healthPercentage = 0;
    w.LoadChangeForm(image, FormCallbacks::DoNothing());
    auto& mammoth = w.GetFormAt<MpActor>(listed);
    REQUIRE(mammoth.IsDead());
    REQUIRE(mammoth.IsRespawning() == isListed);
    w.npcEnabled = false;
  }
}

TEST_CASE("SRP 30/11 deathToListeners sends NPC death to every listener once",
          "[srp-r386][espm]")
{
  for (bool broadcast : { true, false }) {
    auto& p = GetPartOne();
    auto& w = p.worldState;
    w.ConfigureSrpNpcAdmission(Admission());
    auto cfg = Exterior();
    cfg["deathToListeners"] = broadcast;
    w.ConfigureSrpExteriorOriginals(cfg);
    Rules(w);
    auto& mammoth = w.GetFormAt<MpActor>(listed);
    const auto pos = mammoth.GetPos();
    for (uint32_t i = 0; i < 2; ++i) {
      DoConnect(p, i);
      p.CreateActor(0xff001001 + i, pos, 0, 0x3c);
      p.SetUserActor(i, 0xff001001 + i);
      w.GetFormAt<MpActor>(0xff001001 + i).ForceSubscriptionsUpdate();
    }
    REQUIRE(mammoth.GetListeners().count(&w.GetFormAt<MpActor>(0xff001001)));
    REQUIRE(mammoth.GetListeners().count(&w.GetFormAt<MpActor>(0xff001002)));
    w.hosters[listed] = 0xff001001;
    p.Messages().clear();
    mammoth.Kill(nullptr, false);
    REQUIRE(DeathMessagesTo(p, 0) == 1); // hoster: unchanged, never twice
    REQUIRE(DeathMessagesTo(p, 1) == (broadcast ? 1 : 0));
    DoDisconnect(p, 0);
    DoDisconnect(p, 1);
    w.npcEnabled = false;
  }
}

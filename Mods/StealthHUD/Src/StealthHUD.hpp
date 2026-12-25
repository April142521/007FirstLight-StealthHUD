#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <IPluginInterface.hpp>

#include <Glacier/SGameUpdateEvent.hpp>
#include <Glacier/ZEntity.hpp>
#include <Glacier/ZInput.hpp>
#include <Glacier/ZKntCampaign.hpp>
#include <Glacier/ZMath.hpp>
#include <Glacier/ZPathfinder.hpp>
#include <Glacier/ZResourceID.hpp>
#include <Glacier/ZValue.hpp>

#include "NavPathfinder.hpp"

class ZEntitySceneContext;
class ZKntGameProgressionManager;
class ZKntCheckpointEntity;
class ZLevelManager;
class IEntityFactory;
class ZSpatialEntity;

class StealthHUD : public zknt::IPluginInterface {
  public:
    StealthHUD();
    ~StealthHUD() override;

    void Init() override;
    void OnEngineInitialized() override;
    void OnDrawMenu(zknt::IImGuiRenderer* p_Renderer) override;
    void OnDrawUI(zknt::IImGuiRenderer* p_Renderer, bool p_HasFocus) override;
    void OnDraw3D(zknt::IDirectXTKRenderer* p_Renderer) override;
    void OnDepthDraw3D(zknt::IDirectXTKRenderer* p_Renderer) override;

  private:
    enum class EStealthGrade : int {
        Clean = 0,
        Caution = 1,
        Compromised = 2,
    };

    enum class EHudAnchor : int {
        TopLeft = 0,
        TopRight = 1,
        BottomLeft = 2,
        BottomRight = 3,
    };

    enum class ECollectibleCategory : int {
        Card = 0,
        Intel = 1,
        Memento = 2,
        Postcard = 3,
        Legacy = 4,
        Other = 5,
    };

    enum class EProbeValueType : int {
        Bool = 0,
        Int = 1,
        Float = 2,
    };

    enum class EProbeRole : int {
        Alerted = 0,
        InCombat,
        NpcsInCombat,
        TrespasserSpotted,
        EspionageCombat,
        EspionageManhunt,
        EspionageCombatants,
        InEspionageArea,
        Trespassing,
        SoftTrespassing,
        Bluffing,
        ActiveBluffing,
        ConfrontationBluffing,
        AnyNpcBluffed,
        BluffedNpcSeesPlayer,
        ConfrontationEscalation,
        LetterboxActive,
    };

    struct ProbeEntry {
        std::string m_Label;
        std::string m_ResourcePath;
        EProbeValueType m_ValueType = EProbeValueType::Bool;
        EProbeRole m_Role = EProbeRole::Alerted;

        ZEntityRef m_Entity;
        IBoolValue* m_BoolIface = nullptr;
        IIntValue* m_IntIface = nullptr;
        IFloatValue* m_FloatIface = nullptr;

        bool m_SpawnAttempted = false;
        bool m_Disabled = false;
        std::string m_StatusText = "Pending";
        std::string m_PropertySummary;

        bool m_BoolValue = false;
        int32_t m_IntValue = 0;
        float m_FloatValue = 0.0f;
    };

    struct ProbeSnapshot {
        std::string m_Label;
        std::string m_StatusText;
        std::string m_ValueText;
        std::string m_PropertySummary;
        bool m_Active = false;
    };

    struct TrackedCollectible {
        uint64_t m_EntityId = 0;
        uintptr_t m_EntityPtr = 0;
        uintptr_t m_UnlockedProbePtr = 0;
        ZEntityRef m_Entity;
        ZEntityRef m_SpatialEntityRef;
        ZEntityRef m_UnlockedProbeEntity;
        IBoolValue* m_UnlockedIface = nullptr;
        TInterfaceRef<IBoolValue> m_InteractedRef{};
        uintptr_t m_DefinitionKey = 0;
        std::string m_Name;
        std::string m_DisplayTitle;
        std::string m_ParentName;
        std::string m_BlueprintSource;
        std::string m_Interfaces;
        std::string m_Properties;
        std::string m_SpatialSource;
        ECollectibleCategory m_Category = ECollectibleCategory::Other;
        SVector3 m_WorldPos{0.0f, 0.0f, 0.0f};
        int m_SpatialPriority = 0;
        bool m_HasSpatial = false;
        bool m_HasUnlockedProbe = false;
        bool m_IsUnlocked = false;
        bool m_HasInteractedProbe = false;
        bool m_HasInteracted = false;
        bool m_IsActive = true;
        int16_t m_EntityFlags = 0;
    };

    struct TrackedDoor {
        uint64_t m_EntityId = 0;
        ZEntityRef m_DoorEntity;
        ZEntityRef m_SpatialRef;
    };

    struct CollectibleMarkerSnapshot {
        uint64_t m_EntityId = 0;
        std::string m_Name;
        std::string m_DisplayTitle;
        std::string m_ParentName;
        std::string m_Interfaces;
        std::string m_Properties;
        ECollectibleCategory m_Category = ECollectibleCategory::Other;
        SVector3 m_WorldPos{0.0f, 0.0f, 0.0f};
        float m_Distance = 0.0f;
        bool m_HasSpatial = false;
        bool m_HasDefinition = false;
        bool m_HasUnlockedProbe = false;
        bool m_IsUnlocked = false;
        bool m_HasInteractedProbe = false;
        bool m_HasInteracted = false;
        bool m_IsActive = true;
        int16_t m_EntityFlags = 0;
    };

    struct SceneEntityMatch {
        uint64_t m_EntityId = 0;
        std::string m_Name;
        std::string m_Interfaces;
        std::string m_Properties;
    };

    struct PinEventRecord {
        std::string m_TimeText;
        std::string m_EntityName;
        std::string m_InterfaceHint;
        uint32_t m_PinId = 0;
    };

    struct GuidePathSnapshot {
        bool m_Valid = false;
        bool m_IsPartial = false;
        bool m_CrossedLockedDoor = false;
        bool m_IsPinned = false;
        int32_t m_TargetIndex = 0;
        int32_t m_EligibleCount = 0;
        uint64_t m_TargetEntityId = 0;
        ECollectibleCategory m_TargetCategory = ECollectibleCategory::Other;
        std::string m_TargetLabel;
        float m_StraightDistance = 0.0f;
        float m_WalkDistance = 0.0f;
        float m_RemainingGap = 0.0f;
        SVector3 m_PlayerPos{};
        SVector3 m_GoalPos{};
        std::vector<SVector3> m_Points;
        std::vector<SVector3> m_LockedTailPoints;
        NavGraphStats m_NavStats{};
    };

    struct StealthSnapshot {
        EStealthGrade m_Grade = EStealthGrade::Clean;
        std::string m_LiveSubState = "UNSEEN";
        std::string m_CompromiseReason;
        double m_CompromiseTimeSec = 0.0;
        double m_RunElapsedSec = 0.0;
        int32_t m_NpcsInCombat = 0;
        int32_t m_EspionageCombatants = 0;
        float m_ConfrontationPct = 0.0f;
        bool m_InEspionageArea = false;
        bool m_Trespassing = false;
        bool m_Bluffing = false;
        bool m_AnyProbeActive = false;

        bool m_InPlayableMission = false;
        bool m_IsTacSim = false;
        bool m_IsHub = false;
        std::string m_ModeTag = "IDLE";
        std::string m_MissionTitle;
        std::string m_CheckpointTitle;

        std::vector<ProbeSnapshot> m_Probes;
        std::vector<CollectibleMarkerSnapshot> m_Collectibles;
        int32_t m_ActiveCollectiblesInScene = 0;
        int32_t m_CollectiblesInRange = 0;
        GuidePathSnapshot m_GuidePath;
    };

    void LoadSettings();
    void SaveSettings();

    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void UpdateMissionContext();
    void EnsureProbesSpawned();
    void CleanupProbes();
    void PollProbesAndEvaluate(double p_DeltaSec);
    void PublishClearedSnapshot();
    void ResetRunState(const char* p_Reason);

    void RescanCollectibles();
    void PollDynamicCollectibles();
    void UpdateCollectiblePositions();
    void SnapshotLockedDoors(std::vector<NavBlockedOBB>& p_Out) const;
    void UpdateGuidePath(const std::vector<CollectibleMarkerSnapshot>& p_ColSnaps);
    void ScanLoadedSceneEntities();
    bool CanDrawGameplayLive() const;
    static bool IsCollectibleRemaining(const CollectibleMarkerSnapshot& p_Item);

    void DrawStealthOverlay(zknt::IImGuiRenderer* p_Renderer, const StealthSnapshot& p_Snap);
    void DrawCollectibleRadar(zknt::IImGuiRenderer* p_Renderer, const StealthSnapshot& p_Snap);
    void DrawSettingsWindow(zknt::IImGuiRenderer* p_Renderer, const StealthSnapshot& p_Snap);

    bool IsCategoryEnabled(ECollectibleCategory p_Category) const;

    static ZKntCampaignMissionEntity* FindMissionForCheckpoint(ZKntCheckpointEntity* p_Checkpoint);
    static std::optional<EKntMissionType> FindMissionType(ZKntCampaignMissionEntity* p_Mission);
    static ECollectibleCategory ClassifyCollectible(const std::string& p_Name, const std::string& p_ParentName, const std::string& p_Ifaces, const std::string& p_Props);
    static const char* CategoryTag(ECollectibleCategory p_Category);
    static ImVec4 CategoryColor(ECollectibleCategory p_Category);
    static std::string FormatDuration(double p_Seconds);
    static bool ContainsStealthKeywordCI(const std::string& p_Text);
    static bool IsCollectibleInterface(const std::string& p_Ifaces, bool p_IncludeUnlockables);

    DECLARE_PLUGIN_DETOUR(StealthHUD, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene);
    DECLARE_PLUGIN_DETOUR(
        StealthHUD, void, OnSetCurrentCheckpoint, ZKntGameProgressionManager* th, const TEntityRef<ZKntCheckpointEntity>& p_CheckpointEntity
    );
    DECLARE_PLUGIN_DETOUR(StealthHUD, void, OnLevelSetStatePlaying, ZLevelManager* th);
    DECLARE_PLUGIN_DETOUR(
        StealthHUD, void, OnLoadDynamicBrick, ZEntitySceneContext* th, const ZRuntimeResourceID& p_RuntimeResourceID, ZEntityRef p_EntityRef,
        IEntityFactory* p_EntityFactory
    );
    DECLARE_PLUGIN_DETOUR(StealthHUD, void, OnUnloadDynamicBrick, ZEntitySceneContext* th, const ZRuntimeResourceID& p_RuntimeResourceID);
    DECLARE_PLUGIN_DETOUR(StealthHUD, void, OnAddLoadedNavMesh, ZPathfinder* th, const SPendingLoadedNavMesh& p_Pending);
    DECLARE_PLUGIN_DETOUR(StealthHUD, bool, OnRemoveLoadedNavMesh, ZPathfinder* th, ZPathfinderConfiguration* p_Config);
    DECLARE_PLUGIN_DETOUR(StealthHUD, void, OnSignalOutputPin, ZEntityType** p_Entity, uint32_t p_PinId, const ZObjectRef& p_Data);

    bool m_FrameUpdateRegistered = false;
    bool m_PinHookAttached = false;
    bool m_ShowSettingsWindow = false;

    // Stealth HUD settings
    bool m_HudEnabled = true;
    bool m_CompactMode = false;
    bool m_ShowTimer = true;
    bool m_ShowModeBadge = true;
    bool m_ShowSubDetails = true;
    bool m_ShowCollectibleCounterOnPill = true;
    bool m_ShowInCampaign = true;
    bool m_ShowInTacSim = true;
    bool m_ShowInHub = false;
    bool m_HideInCutscenes = true;
    bool m_ResetOnCheckpoint = true;
    int m_Anchor = static_cast<int>(EHudAnchor::TopRight);
    float m_OffsetX = 24.0f;
    float m_OffsetY = 24.0f;
    float m_HudScale = 1.0f;
    float m_HudOpacity = 0.92f;

    // Collectible Radar settings
    bool m_RadarEnabled = true;
    bool m_RadarShowDistance = true;
    bool m_RadarShowName = false;
    bool m_RadarShowOffscreenArrows = true;
    bool m_RadarHideInactive = true;
    bool m_RadarIncludeUnlockables = false;
    float m_RadarMaxDistance = 120.0f;
    float m_RadarOffscreenMaxDistance = 60.0f;
    float m_RadarMarkerScale = 1.0f;
    float m_RadarOpacity = 0.94f;
    bool m_FilterCards = true;
    bool m_FilterIntel = true;
    bool m_FilterMementos = true;
    bool m_FilterPostcards = true;
    bool m_FilterLegacy = true;
    bool m_FilterOther = true;

    // 3D GPS Guide Path settings
    bool m_GuidePathEnabled = false;
    bool m_GuidePathThroughWall = true;
    bool m_GuidePathAnimatedArrows = true;
    bool m_GuidePathAvoidObstacles = true;
    bool m_GuidePathFocusNearby = true;
    float m_GuidePathOpacity = 0.85f;
    std::atomic<uint64_t> m_PinnedCollectibleId{0};

    // Diagnostics & trigger flags
    std::atomic<bool> m_LogFilteredPinSignals{false};
    std::atomic<bool> m_RequestSceneScan{false};
    std::atomic<bool> m_RequestManualReset{false};
    std::atomic<bool> m_RequestRespawnProbes{false};
    std::atomic<bool> m_RequestCollectibleRescan{false};
    std::atomic<bool> m_RequestNavRebuild{false};
    std::atomic<bool> m_RequestPathRecalc{false};
    std::atomic<bool> m_RequestCycleGuideTarget{false};

    // Hotkey inputs
    ZInputAction m_ToggleHudAction;
    ZInputAction m_ToggleRadarAction;
    ZInputAction m_ToggleGuidePathAction;
    ZInputAction m_CycleGuideTargetAction;

    // Game-thread state
    std::vector<ProbeEntry> m_Probes;
    std::vector<TrackedCollectible> m_TrackedCollectibles;
    std::vector<TrackedDoor> m_TrackedDoors;
    double m_DynamicScanAccumSec = 0.0;
    NavPathfinder m_NavPathfinder;
    bool m_NavGraphDirty = true;
    bool m_ForceNavRebuild = false;
    double m_NavRebuildCooldownSec = 0.0;
    double m_PathUpdateAccumSec = 0.0;
    GuidePathSnapshot m_LiveGuidePath;
    ZEntityRef m_LetterboxEntity;
    IBoolValue* m_LetterboxIface = nullptr;
    std::atomic<bool> m_LiveLetterboxActive{false};
    size_t m_LastLoggedCollectibleCount = static_cast<size_t>(-1);
    bool m_ProbesInitialized = false;
    bool m_NeedsProbeRespawn = false;
    bool m_CollectiblesDirty = true;
    double m_CollectibleRescanCooldownSec = 0.0;
    double m_PollAccumulatorSec = 0.0;
    double m_RunElapsedSec = 0.0;
    bool m_CompromisedLatched = false;
    std::string m_CompromiseReason;
    double m_CompromiseTimeSec = 0.0;

    bool m_InPlayableMission = false;
    bool m_IsTacSim = false;
    bool m_IsHub = false;
    std::string m_ModeTag = "IDLE";
    std::string m_MissionTitle;
    std::string m_CheckpointTitle;
    std::string m_LastCheckpointName;

    // Shared snapshots for UI thread
    mutable std::mutex m_StateMutex;
    StealthSnapshot m_Snapshot;

    mutable std::mutex m_DiagMutex;
    std::vector<SceneEntityMatch> m_ScannedEntities;
    std::vector<PinEventRecord> m_RecentPinEvents;
};

DECLARE_ZKNT_PLUGIN(StealthHUD)

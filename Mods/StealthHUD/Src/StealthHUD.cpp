#include "StealthHUD.hpp"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <queue>
#include <unordered_map>
#include <unordered_set>

#include <IconsMaterialDesign.h>

#include <Glacier/Hash.hpp>
#include <Glacier/Reflection.hpp>
#include <Glacier/ZCamera.hpp>
#include <Glacier/ZGameLoopManager.hpp>
#include <Glacier/ZGameTime.hpp>
#include <Glacier/ZKntGameProgressionManager.hpp>
#include <Glacier/ZModule.hpp>
#include <Glacier/ZPlayer.hpp>
#include <Glacier/ZResourceID.hpp>
#include <Glacier/ZScene.hpp>
#include <Glacier/ZSpatialEntity.hpp>
#include <Glacier/ZString.hpp>
#include <Logging.hpp>

namespace {
    // Isolated SEH helpers (no C++ objects with destructors inside __try).
    bool SafeReadBool(IBoolValue* p_Iface, bool* p_Out) noexcept {
        if (!p_Iface || !p_Out) {
            return false;
        }
        __try {
            *p_Out = p_Iface->GetValue();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadInt(IIntValue* p_Iface, int32_t* p_Out) noexcept {
        if (!p_Iface || !p_Out) {
            return false;
        }
        __try {
            *p_Out = p_Iface->GetValue();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadFloat(IFloatValue* p_Iface, float* p_Out) noexcept {
        if (!p_Iface || !p_Out) {
            return false;
        }
        __try {
            *p_Out = p_Iface->GetValue();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadSpatialPos(ZSpatialEntity* p_Spatial, SVector3* p_OutPos) noexcept {
        if (!p_Spatial || !p_OutPos) {
            return false;
        }
        __try {
            const SMatrix s_Mat = p_Spatial->GetObjectToWorldMatrix();
            p_OutPos->x = s_Mat.Trans.x;
            p_OutPos->y = s_Mat.Trans.y;
            p_OutPos->z = s_Mat.Trans.z;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadSpatialMatrix(ZSpatialEntity* p_Spatial, SMatrix* p_OutMat) noexcept {
        if (!p_Spatial || !p_OutMat) {
            return false;
        }
        __try {
            *p_OutMat = p_Spatial->GetObjectToWorldMatrix();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadResourceIndexAt(const void* p_Base, size_t p_Offset, int32_t* p_OutResIndex) noexcept {
        if (!p_Base || !p_OutResIndex) {
            return false;
        }
        __try {
            const auto* s_Ptr = reinterpret_cast<const int32_t*>(reinterpret_cast<uintptr_t>(p_Base) + p_Offset);
            *p_OutResIndex = *s_Ptr;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadBoolInterfaceRefAt(const void* p_Base, size_t p_Offset, TInterfaceRef<IBoolValue>* p_OutRef) noexcept {
        if (!p_Base || !p_OutRef) {
            return false;
        }
        __try {
            const auto s_Ref = *reinterpret_cast<const TInterfaceRef<IBoolValue>*>(reinterpret_cast<uintptr_t>(p_Base) + p_Offset);
            if (!s_Ref.m_pInterfaceRef || reinterpret_cast<uintptr_t>(s_Ref.m_pInterfaceRef) <= 0x10000) {
                return false;
            }
            *p_OutRef = s_Ref;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeIsInterfaceRefValid(const TInterfaceRef<IBoolValue>& p_Ref) noexcept {
        if (!p_Ref.m_pInterfaceRef || reinterpret_cast<uintptr_t>(p_Ref.m_pInterfaceRef) <= 0x10000) {
            return false;
        }
        if (!SDK() || !SDK()->Globals() || !SDK()->Globals()->EntitySlotMetadata || !*SDK()->Globals()->EntitySlotMetadata) {
            return false;
        }
        __try {
            const auto* s_Slots = *SDK()->Globals()->EntitySlotMetadata;
            return p_Ref.m_Validation == s_Slots[p_Ref.m_EntityIndex].GetGeneration();
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeInterfaceRefToEntityRef(const TInterfaceRef<IBoolValue>& p_Ref, ZEntityRef* p_OutRef) noexcept {
        if (!p_OutRef || !SafeIsInterfaceRefValid(p_Ref)) {
            return false;
        }
        __try {
            *p_OutRef = p_Ref.ToEntityRef();
            return p_OutRef->m_pObj != nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadZEntityRefFromResource(int32_t p_ResIndex, ZEntityRef* p_OutRef) noexcept {
        if (p_ResIndex < 0 || !p_OutRef || !SDK() || !SDK()->Globals() || !SDK()->Globals()->ResourceContainer) {
            return false;
        }
        __try {
            auto* s_Container = *SDK()->Globals()->ResourceContainer;
            if (!s_Container) {
                return false;
            }
            const auto& s_Info = s_Container->m_resources[p_ResIndex];
            if (s_Info.status != RESOURCE_STATUS_VALID || !s_Info.resourceData) {
                return false;
            }
            *p_OutRef = *static_cast<const ZEntityRef*>(s_Info.resourceData);
            return p_OutRef->m_pObj != nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadEntityRefFromRaw(const void* p_Addr, bool p_IsInterfaceRef, ZEntityRef* p_OutRef) noexcept {
        if (!p_Addr || !p_OutRef || !SDK() || !SDK()->Globals() || !SDK()->Globals()->EntitySlotMetadata
            || !*SDK()->Globals()->EntitySlotMetadata) {
            return false;
        }
        __try {
            const auto* s_Slots = *SDK()->Globals()->EntitySlotMetadata;
            if (!p_IsInterfaceRef) {
                const auto s_Ref = *reinterpret_cast<const ZEntityRef*>(p_Addr);
                if (!s_Ref.m_pObj || reinterpret_cast<uintptr_t>(s_Ref.m_pObj) <= 0x10000 || s_Ref.m_EntityIndex >= 0x1000000) {
                    return false;
                }
                if (s_Ref.m_Validation != s_Slots[s_Ref.m_EntityIndex].GetGeneration()) {
                    return false;
                }
                if (!s_Ref.GetEntity() || reinterpret_cast<int64_t>(*s_Ref.m_pObj) < 0) {
                    return false;
                }
                *p_OutRef = s_Ref;
                return true;
            }

            const auto s_IfaceRef = *reinterpret_cast<const TInterfaceRef<void>*>(p_Addr);
            if (!s_IfaceRef.m_pInterfaceRef || reinterpret_cast<uintptr_t>(s_IfaceRef.m_pInterfaceRef) <= 0x10000
                || s_IfaceRef.m_EntityIndex >= 0x1000000) {
                return false;
            }
            if (s_IfaceRef.m_Validation != s_Slots[s_IfaceRef.m_EntityIndex].GetGeneration()) {
                return false;
            }
            const auto s_VTable = *reinterpret_cast<const uintptr_t* const*>(s_IfaceRef.m_pInterfaceRef);
            if (!s_VTable || reinterpret_cast<uintptr_t>(s_VTable) <= 0x10000) {
                return false;
            }
            const auto* s_Locator = reinterpret_cast<const RTTICompleteObjectLocator*>(s_VTable[-1]);
            if (!s_Locator || reinterpret_cast<uintptr_t>(s_Locator) <= 0x10000 || s_Locator->signature != 1 || s_Locator->offset > 0x10000) {
                return false;
            }
            auto* s_Impl = reinterpret_cast<ZEntityImpl*>(reinterpret_cast<uintptr_t>(s_IfaceRef.m_pInterfaceRef) - s_Locator->offset);
            ZEntityRef s_Ref{};
            s_Impl->GetID(s_Ref);
            if (!s_Ref.m_pObj || s_Ref.m_EntityIndex != s_IfaceRef.m_EntityIndex || s_Ref.m_Validation != s_IfaceRef.m_Validation) {
                return false;
            }
            *p_OutRef = s_Ref;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeGetSubEntity(
        IEntityBlueprintFactory* p_Factory,
        ZEntityType** p_RootObj,
        int p_Index,
        ZEntityRef* p_OutRef,
        IEntityBlueprintFactory** p_OutSubBp
    ) noexcept {
        if (!p_Factory || !p_RootObj || !p_OutRef) {
            return false;
        }
        __try {
            ZEntityType** s_Obj = p_Factory->GetSubEntity(p_RootObj, p_Index);
            if (!s_Obj || reinterpret_cast<uintptr_t>(s_Obj) <= 0x10000) {
                return false;
            }
            if (reinterpret_cast<int64_t>(*s_Obj) < 0) {
                return false;
            }
            ZEntityRef s_Ref(s_Obj);
            if (!s_Ref || !s_Ref.GetEntity() || !s_Ref->GetType()) {
                return false;
            }
            *p_OutRef = s_Ref;
            if (p_OutSubBp) {
                *p_OutSubBp = p_Factory->GetSubEntityBlueprint(p_Index);
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeGetTemplatePinCounts(const STemplateEntityBlueprint* p_Tbp, size_t* p_OutPins, size_t* p_OutOverrides) noexcept {
        if (!p_Tbp || !p_OutPins || !p_OutOverrides) {
            return false;
        }
        __try {
            const size_t s_Pins = p_Tbp->pinConnections.size();
            const size_t s_Ovs = p_Tbp->pinConnectionOverrides.size();
            *p_OutPins = (s_Pins < 250000) ? s_Pins : 0;
            *p_OutOverrides = (s_Ovs < 100000) ? s_Ovs : 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool TryReadEntityRefProperty(const ZEntityRef& p_Entity, uint32_t p_PropHash, ZEntityRef* p_OutRef) {
        if (!p_Entity || !p_Entity.m_pObj || !p_OutRef) {
            return false;
        }
        const auto* s_Impl = p_Entity.GetEntity();
        if (!s_Impl) {
            return false;
        }
        const auto* s_Type = s_Impl->GetType();
        if (!s_Type || !s_Type->m_pPropertyData) {
            return false;
        }
        const SPropertyData* s_Prop = s_Type->FindProperty(p_PropHash);
        if (!s_Prop || !s_Prop->m_pPropertyInfo || !s_Prop->m_pPropertyInfo->m_Type) {
            return false;
        }
        const auto* s_TypeInfo = s_Prop->m_pPropertyInfo->m_Type->GetTypeInfo();
        if (!s_TypeInfo || !s_TypeInfo->pszTypeName) {
            return false;
        }
        const std::string_view s_TypeName(s_TypeInfo->pszTypeName);
        const bool s_IsIfaceRef = s_TypeName.find("TInterfaceRef") != std::string_view::npos;
        const bool s_IsEntRef = s_TypeName.find("TEntityRef") != std::string_view::npos || s_TypeName == "ZEntityRef";
        if (!s_IsIfaceRef && !s_IsEntRef) {
            return false;
        }
        const void* s_Addr = reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(p_Entity.m_pObj) + s_Prop->m_nPropertyOffset);
        return SafeReadEntityRefFromRaw(s_Addr, s_IsIfaceRef, p_OutRef);
    }

    bool SafeReadPinConnection(
        const STemplateEntityBlueprint* p_Tbp,
        size_t p_Idx,
        int32_t* p_OutFrom,
        int32_t* p_OutTo
    ) noexcept {
        if (!p_Tbp || !p_OutFrom || !p_OutTo) {
            return false;
        }
        __try {
            if (p_Idx >= p_Tbp->pinConnections.size()) {
                return false;
            }
            const auto& s_Conn = p_Tbp->pinConnections[p_Idx];
            *p_OutFrom = s_Conn.fromID;
            *p_OutTo = s_Conn.toID;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadPinOverride(
        const STemplateEntityBlueprint* p_Tbp,
        size_t p_Idx,
        int32_t* p_OutFromIdx,
        int32_t* p_OutFromExt,
        int32_t* p_OutToIdx,
        int32_t* p_OutToExt
    ) noexcept {
        if (!p_Tbp || !p_OutFromIdx || !p_OutFromExt || !p_OutToIdx || !p_OutToExt) {
            return false;
        }
        __try {
            if (p_Idx >= p_Tbp->pinConnectionOverrides.size()) {
                return false;
            }
            const auto& s_Conn = p_Tbp->pinConnectionOverrides[p_Idx];
            *p_OutFromIdx = s_Conn.fromEntity.entityIndex;
            *p_OutFromExt = s_Conn.fromEntity.externalSceneIndex;
            *p_OutToIdx = s_Conn.toEntity.entityIndex;
            *p_OutToExt = s_Conn.toEntity.externalSceneIndex;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    struct BfsVisitKey {
        uintptr_t m_Factory = 0;
        uintptr_t m_Entity = 0;

        bool operator==(const BfsVisitKey& p_Other) const noexcept {
            return m_Factory == p_Other.m_Factory && m_Entity == p_Other.m_Entity;
        }
    };

    struct BfsVisitKeyHash {
        size_t operator()(const BfsVisitKey& p_Key) const noexcept {
            const size_t h1 = std::hash<uintptr_t>{}(p_Key.m_Factory);
            const size_t h2 = std::hash<uintptr_t>{}(p_Key.m_Entity);
            return h1 ^ (h2 * 0x9E3779B97F4A7C15ULL + 0x9E3779B9ULL + (h1 << 6) + (h1 >> 2));
        }
    };

    bool SafeReadDoorLockInfo(
        const void* p_DoorEntity,
        uint8_t* p_OutState,
        uint8_t* p_OutOpenDisabled,
        SVector3* p_OutGlobalSize
    ) noexcept {
        if (!p_DoorEntity || !p_OutState || !p_OutOpenDisabled || !p_OutGlobalSize) {
            return false;
        }
        __try {
            const auto s_Base = reinterpret_cast<uintptr_t>(p_DoorEntity);
            // Verified in 007FirstLight.exe v1.4.1.0:
            //   ZDoorEntity::m_vGlobalSize    @ +0x140 (SVector3)
            //   ZDoorEntity::m_isOpenDisabled @ +0x18F (uint8_t)
            //   ZDoorEntity::DoorStateValue   @ +0x209 (uint8_t: 1/2/3/0x10=locked, 0x0F=disabled, 0=closed unlocked, 4..9=open)
            *p_OutGlobalSize = *reinterpret_cast<const SVector3*>(s_Base + 0x140);
            *p_OutOpenDisabled = *reinterpret_cast<const uint8_t*>(s_Base + 0x18F);
            *p_OutState = *reinterpret_cast<const uint8_t*>(s_Base + 0x209);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadZStringViewAt(const void* p_Base, size_t p_Offset, const char** p_OutPtr, uint32_t* p_OutLen) noexcept {
        if (!p_Base || !p_OutPtr || !p_OutLen) {
            return false;
        }
        __try {
            const auto* s_Str = reinterpret_cast<const ZString*>(reinterpret_cast<uintptr_t>(p_Base) + p_Offset);
            const char* s_Chars = s_Str->c_str();
            const uint32_t s_Len = s_Str->size();
            if (!s_Chars || s_Len == 0 || s_Len > 256 || reinterpret_cast<uintptr_t>(s_Chars) <= 0x10000) {
                return false;
            }
            // Touch first byte inside SEH to verify pointer is readable.
            volatile char s_Probe = s_Chars[0];
            (void)s_Probe;
            *p_OutPtr = s_Chars;
            *p_OutLen = s_Len;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool HasInterfaceTypeFast(const ZEntityType* p_Type, const STypeID* p_Target) noexcept {
        if (!p_Type || !p_Target || !p_Type->m_pInterfaceData) {
            return false;
        }
        for (const auto& s_Iface : *p_Type->m_pInterfaceData) {
            if (s_Iface.m_Type == p_Target) {
                return true;
            }
        }
        return false;
    }

    std::string SanitizeAsciiDisplay(std::string_view p_In) {
        std::string s_Out;
        s_Out.reserve(p_In.size());
        for (unsigned char c : p_In) {
            if (c >= 0x20 && c <= 0x7E) {
                s_Out.push_back(static_cast<char>(c));
            }
        }
        return s_Out;
    }

    std::string SafeZStringToStd(const ZString& p_Str) {
        const char* s_Ptr = p_Str.c_str();
        const uint32_t s_Len = p_Str.size();
        if (!s_Ptr || s_Len == 0) {
            return {};
        }
        return std::string(s_Ptr, s_Len);
    }

    std::string ToLowerAscii(std::string_view p_Input) {
        std::string s_Out(p_Input.begin(), p_Input.end());
        std::transform(s_Out.begin(), s_Out.end(), s_Out.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return s_Out;
    }

    std::string DescribeEntityProperties(const ZEntityRef& p_Entity, bool& p_OutHasUnboundRefProperty) {
        p_OutHasUnboundRefProperty = false;
        const auto* s_Impl = p_Entity.GetEntity();
        if (!s_Impl) {
            return "";
        }
        const auto* s_Type = s_Impl->GetType();
        if (!s_Type || !s_Type->m_pPropertyData) {
            return "none";
        }

        std::string s_Summary;
        const size_t s_Count = s_Type->m_pPropertyData->size();
        for (size_t i = 0; i < s_Count; ++i) {
            const auto& s_Prop = (*s_Type->m_pPropertyData)[i];
            const auto* s_PropInfo = s_Prop.m_pPropertyInfo;
            if (!s_PropInfo || !s_PropInfo->m_Type) {
                continue;
            }

            const auto* s_TypeInfo = s_PropInfo->m_Type->GetTypeInfo();
            const char* s_TypeName = (s_TypeInfo && s_TypeInfo->pszTypeName) ? s_TypeInfo->pszTypeName : "?";

            // Matches EditorServer/EntityProperties: resource or unnamed properties do not live inside SNamedPropertyInfo.
            std::string s_PropName;
            const bool s_IsResource = s_TypeInfo && s_TypeInfo->IsResource();
            const auto* s_Named = s_Prop.GetPropertyInfo();
            if (!s_IsResource && s_Named && s_Named->m_nPropertyID == s_Prop.m_nPropertyID
                && reinterpret_cast<uintptr_t>(s_Named->m_pszPropertyName) > 0x10000) {
                s_PropName = s_Named->m_pszPropertyName;
            }
            else {
                char s_HexBuf[16];
                std::snprintf(s_HexBuf, sizeof(s_HexBuf), "~%08X", s_Prop.m_nPropertyID);
                s_PropName = s_HexBuf;
            }

            const std::string s_LowerType = ToLowerAscii(s_TypeName);
            if (s_LowerType.find("tentityref") != std::string::npos || s_LowerType.find("tinterfaceref") != std::string::npos
                || s_LowerType.find("zentityref") != std::string::npos) {
                p_OutHasUnboundRefProperty = true;
            }

            if (!s_Summary.empty()) {
                s_Summary += ", ";
            }
            s_Summary += s_PropName;
            s_Summary += ":";
            s_Summary += s_TypeName;
        }
        return s_Summary.empty() ? "none" : s_Summary;
    }

    std::string DescribeEntityInterfaces(const ZEntityRef& p_Entity) {
        const auto* s_Impl = p_Entity.GetEntity();
        if (!s_Impl) {
            return "";
        }
        const auto* s_Type = s_Impl->GetType();
        if (!s_Type || !s_Type->m_pInterfaceData) {
            return "";
        }

        std::string s_Out;
        for (const auto& s_Iface : *s_Type->m_pInterfaceData) {
            if (!s_Iface.m_Type || !s_Iface.m_Type->GetTypeInfo() || !s_Iface.m_Type->GetTypeInfo()->pszTypeName) {
                continue;
            }
            const char* s_Name = s_Iface.m_Type->GetTypeInfo()->pszTypeName;
            if (std::string_view(s_Name) == "IEntity" || std::string_view(s_Name) == "ZEntityImpl"
                || std::string_view(s_Name) == "IComponentInterface") {
                continue;
            }
            if (!s_Out.empty()) {
                s_Out += ", ";
            }
            s_Out += s_Name;
        }
        return s_Out;
    }

    bool IsReasonableWorldPos(const SVector3& p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return false;
        }
        // Skip unplaced origin placeholders (including (0,0,0.1) mid-stream prompt anchors) or absurd coordinates.
        const float s_MagSq = p.x * p.x + p.y * p.y + p.z * p.z;
        return s_MagSq > 0.25f && s_MagSq < 1.0e10f;
    }

    ZEntityRef FindBestSpatialEntity(const ZEntityRef& p_Entity, SVector3& p_OutPos, ZEntityRef* p_OutOriginFallback = nullptr) {
        if (!p_Entity) {
            return {};
        }

        auto s_CheckSp = [&](const ZEntityRef& p_Ref) -> bool {
            if (auto* s_Sp = p_Ref.QueryInterface<ZSpatialEntity>()) {
                SVector3 s_Pos{};
                if (SafeReadSpatialPos(s_Sp, &s_Pos)) {
                    if (IsReasonableWorldPos(s_Pos)) {
                        p_OutPos = s_Pos;
                        return true;
                    }
                    if (p_OutOriginFallback && !*p_OutOriginFallback) {
                        *p_OutOriginFallback = p_Ref;
                    }
                }
            }
            return false;
        };

        if (s_CheckSp(p_Entity)) {
            return p_Entity;
        }

        ZEntityRef s_Cur = p_Entity.GetLogicalParent();
        for (int s_Depth = 0; s_Depth < 16 && s_Cur; ++s_Depth) {
            if (s_CheckSp(s_Cur)) {
                return s_Cur;
            }
            s_Cur = s_Cur.GetLogicalParent();
        }

        ZEntityRef s_Owner = p_Entity.GetOwningEntity();
        for (int s_Depth = 0; s_Depth < 8 && s_Owner; ++s_Depth) {
            if (s_CheckSp(s_Owner)) {
                return s_Owner;
            }
            s_Owner = s_Owner.GetLogicalParent();
        }

        return {};
    }

    ZEntityRef FindChildSpatialEntity(
        IEntityBlueprintFactory* p_Factory,
        const ZEntityRef& p_Root,
        SVector3& p_OutPos,
        ZEntityRef* p_OutOriginFallback = nullptr,
        uint64_t p_MaxScan = 96
    ) {
        if (!p_Factory || !p_Root || !p_Root.m_pObj) {
            return {};
        }
        const uint64_t s_Count = std::min<uint64_t>(p_Factory->GetSubEntitiesCount(), p_MaxScan);
        for (uint64_t i = 0; i < s_Count; ++i) {
            ZEntityRef s_Child = p_Factory->GetSubEntity(p_Root.m_pObj, static_cast<int>(i));
            if (!s_Child || !s_Child.m_pObj || !s_Child.GetEntity() || reinterpret_cast<int64_t>(*s_Child.m_pObj) < 0) {
                continue;
            }
            if (auto* s_Sp = s_Child.QueryInterface<ZSpatialEntity>()) {
                SVector3 s_Pos{};
                if (SafeReadSpatialPos(s_Sp, &s_Pos)) {
                    if (IsReasonableWorldPos(s_Pos)) {
                        p_OutPos = s_Pos;
                        return s_Child;
                    }
                    if (p_OutOriginFallback && !*p_OutOriginFallback) {
                        *p_OutOriginFallback = s_Child;
                    }
                }
            }
        }
        return {};
    }

    bool TryGetViewerPosition(SVector3& p_OutPos) {
        if (auto* s_Cam = SDK()->Functions()->GetCurrentCamera->Call()) {
            if (SafeReadSpatialPos(s_Cam, &p_OutPos)) {
                return true;
            }
        }
        if (SDK()->Globals()->LocalPlayerData && SDK()->Globals()->LocalPlayerData->m_pCharacterImpl) {
            auto s_Char = SDK()->Globals()->LocalPlayerData->m_pCharacterImpl->m_pCharacter;
            if (s_Char && SafeReadSpatialPos(s_Char.m_pInterfaceRef, &p_OutPos)) {
                return true;
            }
        }
        return false;
    }

    bool TryGetPlayerFeetPosition(SVector3& p_OutPos) {
        if (SDK()->Globals()->LocalPlayerData && SDK()->Globals()->LocalPlayerData->m_pCharacterImpl) {
            auto s_Char = SDK()->Globals()->LocalPlayerData->m_pCharacterImpl->m_pCharacter;
            if (s_Char && SafeReadSpatialPos(s_Char.m_pInterfaceRef, &p_OutPos)) {
                return true;
            }
        }
        if (auto* s_Cam = SDK()->Functions()->GetCurrentCamera->Call()) {
            if (SafeReadSpatialPos(s_Cam, &p_OutPos)) {
                p_OutPos.z -= 1.55f;
                return true;
            }
        }
        return false;
    }

    float Distance3D(const SVector3& a, const SVector3& b) {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        const float dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
}

StealthHUD::StealthHUD()
    : m_ToggleHudAction("ToggleStealthHud")
    , m_ToggleRadarAction("ToggleCollectibleRadar")
    , m_ToggleGuidePathAction("ToggleGuidePath")
    , m_CycleGuideTargetAction("CycleGuideTarget") {
    m_Probes = {
        {
            .m_Label = "Alerted State",
            .m_ResourcePath = "[modules:/zclisalertedstateactiveentity.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::Alerted,
        },
        {
            .m_Label = "Player In Combat",
            .m_ResourcePath = "[modules:/zclisplayerincombatstate.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::InCombat,
        },
        {
            .m_Label = "NPCs In Combat",
            .m_ResourcePath = "[modules:/zclgetnumberofnpcsincombat.class].entitytype",
            .m_ValueType = EProbeValueType::Int,
            .m_Role = EProbeRole::NpcsInCombat,
        },
        {
            .m_Label = "Trespasser Spotted",
            .m_ResourcePath = "[modules:/zclaihasanynpcidentifiedtrespasserinsightentity.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::TrespasserSpotted,
        },
        {
            .m_Label = "Espionage Area Combat",
            .m_ResourcePath = "[modules:/zclaiisanytacticalespionageareaincombat.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::EspionageCombat,
        },
        {
            .m_Label = "Espionage Area Manhunt",
            .m_ResourcePath = "[modules:/zclaiistacticalespionageareainmanhunt.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::EspionageManhunt,
        },
        {
            .m_Label = "Espionage Combatants",
            .m_ResourcePath = "[modules:/zclainumberoftacticalespionagecombatants.class].entitytype",
            .m_ValueType = EProbeValueType::Int,
            .m_Role = EProbeRole::EspionageCombatants,
        },
        {
            .m_Label = "Inside Espionage Area",
            .m_ResourcePath = "[modules:/zclisplayerinsidetacticalespionagearea.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::InEspionageArea,
        },
        {
            .m_Label = "Trespassing",
            .m_ResourcePath = "[modules:/zclisplayertrespassing.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::Trespassing,
        },
        {
            .m_Label = "Soft Trespassing",
            .m_ResourcePath = "[modules:/zclisplayeringameplayareasofttrespassing.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::SoftTrespassing,
        },
        {
            .m_Label = "Player Bluffing",
            .m_ResourcePath = "[modules:/zclisplayerbluffingentity.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::Bluffing,
        },
        {
            .m_Label = "Active Bluffing",
            .m_ResourcePath = "[modules:/zclisplayeractivebluffingentity.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::ActiveBluffing,
        },
        {
            .m_Label = "Confrontation Bluffing",
            .m_ResourcePath = "[modules:/zclisplayerconfrontationbluffingentity.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::ConfrontationBluffing,
        },
        {
            .m_Label = "Any NPC Bluffed",
            .m_ResourcePath = "[modules:/zclaiisanynpcbluffed.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::AnyNpcBluffed,
        },
        {
            .m_Label = "Bluffed NPC Sees Player",
            .m_ResourcePath = "[modules:/zclaicananybluffedhumannpcseeplayer.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::BluffedNpcSeesPlayer,
        },
        {
            .m_Label = "Confrontation Escalation",
            .m_ResourcePath = "[modules:/zclaiconfrontationescalationpercentage.class].entitytype",
            .m_ValueType = EProbeValueType::Float,
            .m_Role = EProbeRole::ConfrontationEscalation,
        },
        {
            .m_Label = "Letterbox / Cutscene",
            .m_ResourcePath = "[modules:/zisletterboxactiveentity.class].entitytype",
            .m_ValueType = EProbeValueType::Bool,
            .m_Role = EProbeRole::LetterboxActive,
        },
    };
}

StealthHUD::~StealthHUD() {
    if (m_FrameUpdateRegistered && SDK() && SDK()->Globals() && SDK()->Globals()->GameLoopManager) {
        const ZMemberDelegate<StealthHUD, void(const SGameUpdateEvent&)> s_Delegate(this, &StealthHUD::OnFrameUpdate);
        SDK()->Globals()->GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
        m_FrameUpdateRegistered = false;
    }

    CleanupProbes();
}

void StealthHUD::Init() {
    LoadSettings();

    SDK()->Hooks()->ZEntitySceneContext_ClearScene->AddDetour(this, &StealthHUD::OnClearScene);
    SDK()->Hooks()->ZKntGameProgressionManager_SetCurrentCheckpoint->AddDetour(this, &StealthHUD::OnSetCurrentCheckpoint);
    SDK()->Hooks()->ZLevelManager_SetStatePlaying->AddDetour(this, &StealthHUD::OnLevelSetStatePlaying);
    SDK()->Hooks()->ZEntitySceneContext_LoadDynamicBrick->AddDetour(this, &StealthHUD::OnLoadDynamicBrick);
    SDK()->Hooks()->ZEntitySceneContext_UnloadDynamicBrick->AddDetour(this, &StealthHUD::OnUnloadDynamicBrick);
    SDK()->Hooks()->ZPathfinder_AddLoadedNavMesh->AddDetour(this, &StealthHUD::OnAddLoadedNavMesh);
    SDK()->Hooks()->ZPathfinder_RemoveLoadedNavMesh->AddDetour(this, &StealthHUD::OnRemoveLoadedNavMesh);

    Logger::Info("[StealthHUD] Initialized (Stealth Indicator + Collectible Radar + 3D GPS Guide).");
}

void StealthHUD::OnEngineInitialized() {
    if (!m_FrameUpdateRegistered && SDK()->Globals()->GameLoopManager) {
        const ZMemberDelegate<StealthHUD, void(const SGameUpdateEvent&)> s_Delegate(this, &StealthHUD::OnFrameUpdate);
        SDK()->Globals()->GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
        m_FrameUpdateRegistered = true;
    }

    const char* s_Bindings = "StealthHUDInput={"
                             "ToggleStealthHud=tap(kb,f7);"
                             "ToggleCollectibleRadar=tap(kb,f6);"
                             "ToggleGuidePath=tap(kb,f8);"
                             "CycleGuideTarget=tap(kb,f9);};";

    if (auto* s_InputContext = SDK()->Functions()->GetGlobalInputContext->Call()) {
        SDK()->Functions()->AddBindings->Call(s_Bindings, s_InputContext);
    }

    m_CollectiblesDirty = true;
    m_NavGraphDirty = true;
    Logger::Info("[StealthHUD] Engine initialized (F6: Radar, F7: Stealth HUD, F8: 3D GPS Guide, F9: Next Target).");
}

void StealthHUD::LoadSettings() {
    m_HudEnabled = GetSettingBool("hud", "enabled", true);
    m_CompactMode = GetSettingBool("hud", "compact_mode", false);
    m_ShowTimer = GetSettingBool("hud", "show_timer", true);
    m_ShowModeBadge = GetSettingBool("hud", "show_mode_badge", true);
    m_ShowSubDetails = GetSettingBool("hud", "show_sub_details", true);
    m_ShowCollectibleCounterOnPill = GetSettingBool("hud", "show_collectible_counter", true);
    m_ShowInCampaign = GetSettingBool("hud", "show_in_campaign", true);
    m_ShowInTacSim = GetSettingBool("hud", "show_in_tacsim", true);
    m_ShowInHub = GetSettingBool("hud", "show_in_hub", false);
    m_HideInCutscenes = GetSettingBool("hud", "hide_in_cutscenes", true);
    m_ResetOnCheckpoint = GetSettingBool("hud", "reset_on_checkpoint", true);
    m_Anchor = static_cast<int>(std::clamp<int64_t>(GetSettingInt("hud", "anchor", static_cast<int64_t>(EHudAnchor::TopRight)), 0, 3));
    m_OffsetX = static_cast<float>(GetSettingDouble("hud", "offset_x", 24.0));
    m_OffsetY = static_cast<float>(GetSettingDouble("hud", "offset_y", 24.0));
    m_HudScale = static_cast<float>(std::clamp(GetSettingDouble("hud", "scale", 1.0), 0.7, 2.0));
    m_HudOpacity = static_cast<float>(std::clamp(GetSettingDouble("hud", "opacity", 0.92), 0.2, 1.0));

    m_RadarEnabled = GetSettingBool("radar", "enabled", true);
    m_RadarShowDistance = GetSettingBool("radar", "show_distance", true);
    m_RadarShowName = GetSettingBool("radar", "show_name", false);
    m_RadarShowOffscreenArrows = GetSettingBool("radar", "show_offscreen_arrows", true);
    m_RadarHideInactive = GetSettingBool("radar", "hide_inactive", true);
    m_RadarIncludeUnlockables = GetSettingBool("radar", "include_unlockables", false);
    m_RadarMaxDistance = static_cast<float>(std::clamp(GetSettingDouble("radar", "max_distance", 120.0), 10.0, 500.0));
    m_RadarOffscreenMaxDistance = static_cast<float>(std::clamp(GetSettingDouble("radar", "offscreen_max_distance", 60.0), 5.0, 200.0));
    m_RadarMarkerScale = static_cast<float>(std::clamp(GetSettingDouble("radar", "marker_scale", 1.0), 0.6, 2.0));
    m_RadarOpacity = static_cast<float>(std::clamp(GetSettingDouble("radar", "opacity", 0.94), 0.2, 1.0));
    m_FilterCards = GetSettingBool("radar", "filter_cards", true);
    m_FilterIntel = GetSettingBool("radar", "filter_intel", true);
    m_FilterMementos = GetSettingBool("radar", "filter_mementos", true);
    m_FilterPostcards = GetSettingBool("radar", "filter_postcards", true);
    m_FilterLegacy = GetSettingBool("radar", "filter_legacy", true);
    m_FilterOther = GetSettingBool("radar", "filter_other", true);

    m_GuidePathEnabled = GetSettingBool("guide", "enabled", false);
    m_GuidePathThroughWall = GetSettingBool("guide", "through_wall", true);
    m_GuidePathAnimatedArrows = GetSettingBool("guide", "animated_arrows", true);
    m_GuidePathAvoidObstacles = GetSettingBool("guide", "avoid_obstacles", true);
    m_GuidePathFocusNearby = GetSettingBool("guide", "focus_nearby", true);
    m_GuidePathOpacity = static_cast<float>(std::clamp(GetSettingDouble("guide", "opacity", 0.85), 0.2, 1.0));
}

void StealthHUD::SaveSettings() {
    SetSettingBool("hud", "enabled", m_HudEnabled);
    SetSettingBool("hud", "compact_mode", m_CompactMode);
    SetSettingBool("hud", "show_timer", m_ShowTimer);
    SetSettingBool("hud", "show_mode_badge", m_ShowModeBadge);
    SetSettingBool("hud", "show_sub_details", m_ShowSubDetails);
    SetSettingBool("hud", "show_collectible_counter", m_ShowCollectibleCounterOnPill);
    SetSettingBool("hud", "show_in_campaign", m_ShowInCampaign);
    SetSettingBool("hud", "show_in_tacsim", m_ShowInTacSim);
    SetSettingBool("hud", "show_in_hub", m_ShowInHub);
    SetSettingBool("hud", "hide_in_cutscenes", m_HideInCutscenes);
    SetSettingBool("hud", "reset_on_checkpoint", m_ResetOnCheckpoint);
    SetSettingInt("hud", "anchor", m_Anchor);
    SetSettingDouble("hud", "offset_x", m_OffsetX);
    SetSettingDouble("hud", "offset_y", m_OffsetY);
    SetSettingDouble("hud", "scale", m_HudScale);
    SetSettingDouble("hud", "opacity", m_HudOpacity);

    SetSettingBool("radar", "enabled", m_RadarEnabled);
    SetSettingBool("radar", "show_distance", m_RadarShowDistance);
    SetSettingBool("radar", "show_name", m_RadarShowName);
    SetSettingBool("radar", "show_offscreen_arrows", m_RadarShowOffscreenArrows);
    SetSettingBool("radar", "hide_inactive", m_RadarHideInactive);
    SetSettingBool("radar", "include_unlockables", m_RadarIncludeUnlockables);
    SetSettingDouble("radar", "max_distance", m_RadarMaxDistance);
    SetSettingDouble("radar", "offscreen_max_distance", m_RadarOffscreenMaxDistance);
    SetSettingDouble("radar", "marker_scale", m_RadarMarkerScale);
    SetSettingDouble("radar", "opacity", m_RadarOpacity);
    SetSettingBool("radar", "filter_cards", m_FilterCards);
    SetSettingBool("radar", "filter_intel", m_FilterIntel);
    SetSettingBool("radar", "filter_mementos", m_FilterMementos);
    SetSettingBool("radar", "filter_postcards", m_FilterPostcards);
    SetSettingBool("radar", "filter_legacy", m_FilterLegacy);
    SetSettingBool("radar", "filter_other", m_FilterOther);

    SetSettingBool("guide", "enabled", m_GuidePathEnabled);
    SetSettingBool("guide", "through_wall", m_GuidePathThroughWall);
    SetSettingBool("guide", "animated_arrows", m_GuidePathAnimatedArrows);
    SetSettingBool("guide", "avoid_obstacles", m_GuidePathAvoidObstacles);
    SetSettingBool("guide", "focus_nearby", m_GuidePathFocusNearby);
    SetSettingDouble("guide", "opacity", m_GuidePathOpacity);
}

void StealthHUD::OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent) {
    // Only poll input actions once local player exists (matches Cheats/FreeCam safety).
    const bool s_PlayerReady = SDK()->Globals()->LocalPlayerData && SDK()->Globals()->LocalPlayerData->m_pCharacterImpl
                               && static_cast<bool>(SDK()->Globals()->LocalPlayerData->m_pCharacterImpl->m_pCharacter);

    if (s_PlayerReady) {
        if (m_ToggleHudAction.Digital()) {
            m_HudEnabled = !m_HudEnabled;
            SaveSettings();
            Logger::Info("[StealthHUD] Stealth indicator {}.", m_HudEnabled ? "enabled" : "hidden");
        }

        if (m_ToggleRadarAction.Digital()) {
            m_RadarEnabled = !m_RadarEnabled;
            SaveSettings();
            Logger::Info("[StealthHUD] Collectible radar {}.", m_RadarEnabled ? "enabled" : "hidden");
        }

        if (m_ToggleGuidePathAction.Digital()) {
            m_GuidePathEnabled = !m_GuidePathEnabled;
            m_PathUpdateAccumSec = 10.0;
            m_PollAccumulatorSec = 1.0;
            SaveSettings();
            Logger::Info("[StealthHUD] 3D GPS guide path {}.", m_GuidePathEnabled ? "enabled" : "hidden");
        }

        if (m_CycleGuideTargetAction.Digital()) {
            if (!m_GuidePathEnabled) {
                m_GuidePathEnabled = true;
                SaveSettings();
            }
            m_RequestCycleGuideTarget.store(true, std::memory_order_release);
            m_PathUpdateAccumSec = 10.0;
            m_PollAccumulatorSec = 1.0;
        }
    }

    // Dynamically attach/detach high-frequency SignalOutputPin detour only when requested.
    const bool s_WantPinLog = m_LogFilteredPinSignals.load(std::memory_order_acquire);
    if (s_WantPinLog && !m_PinHookAttached) {
        SDK()->Hooks()->SignalOutputPin->AddDetour(this, &StealthHUD::OnSignalOutputPin);
        m_PinHookAttached = true;
    }
    else if (!s_WantPinLog && m_PinHookAttached) {
        SDK()->Hooks()->SignalOutputPin->RemoveDetour(&StealthHUD::OnSignalOutputPin);
        m_PinHookAttached = false;
    }

    if (m_RequestManualReset.exchange(false, std::memory_order_acq_rel)) {
        ResetRunState("Manual reset");
    }

    if (m_RequestRespawnProbes.exchange(false, std::memory_order_acq_rel)) {
        CleanupProbes();
        m_NeedsProbeRespawn = true;
    }

    if (m_RequestCollectibleRescan.exchange(false, std::memory_order_acq_rel)) {
        m_CollectiblesDirty = true;
        m_CollectibleRescanCooldownSec = 0.0;
        m_LastLoggedCollectibleCount = static_cast<size_t>(-1);
    }

    if (m_RequestNavRebuild.exchange(false, std::memory_order_acq_rel)) {
        m_NavGraphDirty = true;
        m_ForceNavRebuild = true;
        m_NavRebuildCooldownSec = 0.0;
        m_PathUpdateAccumSec = 10.0;
    }

    if (m_RequestPathRecalc.exchange(false, std::memory_order_acq_rel)) {
        m_PathUpdateAccumSec = 10.0;
        m_PollAccumulatorSec = 1.0;
    }

    if (m_RequestCycleGuideTarget.load(std::memory_order_acquire)) {
        m_PathUpdateAccumSec = 10.0;
        m_PollAccumulatorSec = 1.0;
    }

    if (m_RequestSceneScan.exchange(false, std::memory_order_acq_rel)) {
        ScanLoadedSceneEntities();
    }

    auto* s_Sceneflow = SDK()->Globals()->GameSceneflowModule;
    auto* s_SceneCtx = s_Sceneflow ? s_Sceneflow->m_pEntitySceneContext : nullptr;
    const bool s_ScenePlaying = s_SceneCtx && s_SceneCtx->m_LoadingStage == ESceneLoadingStage::eLoading_ScenePlaying;

    if (!s_ScenePlaying) {
        m_LiveLetterboxActive.store(false, std::memory_order_release);
        return;
    }

    if (!m_ProbesInitialized || m_NeedsProbeRespawn) {
        UpdateMissionContext();
        if (m_InPlayableMission || m_IsHub) {
            EnsureProbesSpawned();
        }
    }

    bool s_LetterboxActive = false;
    if (m_LetterboxEntity && m_LetterboxEntity.IsValid() && m_LetterboxIface) {
        if (!SafeReadBool(m_LetterboxIface, &s_LetterboxActive)) {
            m_LetterboxIface = nullptr;
            s_LetterboxActive = false;
        }
    }
    m_LiveLetterboxActive.store(s_LetterboxActive, std::memory_order_release);

    const double s_RealDt = std::max(0.0, p_UpdateEvent.m_RealTimeDelta.ToSeconds());
    if (m_CollectibleRescanCooldownSec > 0.0) {
        m_CollectibleRescanCooldownSec = std::max(0.0, m_CollectibleRescanCooldownSec - s_RealDt);
    }
    if (m_NavRebuildCooldownSec > 0.0) {
        m_NavRebuildCooldownSec = std::max(0.0, m_NavRebuildCooldownSec - s_RealDt);
    }

    if (m_CollectiblesDirty && m_CollectibleRescanCooldownSec <= 0.0 && (m_InPlayableMission || (m_IsHub && m_ShowInHub))) {
        m_CollectiblesDirty = false;
        m_CollectibleRescanCooldownSec = 2.5;
        m_DynamicScanAccumSec = 0.0;
        RescanCollectibles();
        m_PathUpdateAccumSec = 10.0;
    }

    if ((m_InPlayableMission || (m_IsHub && m_ShowInHub)) && (m_RadarEnabled || m_GuidePathEnabled)) {
        m_DynamicScanAccumSec += s_RealDt;
        if (m_DynamicScanAccumSec >= 2.0) {
            m_DynamicScanAccumSec = 0.0;
            PollDynamicCollectibles();
        }
    }

    if (m_GuidePathEnabled && (m_InPlayableMission || (m_IsHub && m_ShowInHub)) && (m_ForceNavRebuild || !m_TrackedCollectibles.empty())) {
        auto* s_Pf = SDK()->Globals()->Pathfinder;
        if (s_Pf && (m_NavGraphDirty || !m_NavPathfinder.HasGraph()) && m_NavRebuildCooldownSec <= 0.0) {
            const bool s_Force = m_ForceNavRebuild;
            m_NavGraphDirty = false;
            m_ForceNavRebuild = false;
            m_NavRebuildCooldownSec = 2.0;
            m_NavPathfinder.RebuildFromPathfinder(s_Pf, s_Force);
            m_PathUpdateAccumSec = 10.0;
        }
    }

    const bool s_Paused = SDK()->Globals()->GameTimeManager && SDK()->Globals()->GameTimeManager->m_bPaused;
    const double s_GameDt = s_Paused ? 0.0 : std::max(0.0, p_UpdateEvent.m_GameTimeDelta.ToSeconds());

    if (m_InPlayableMission && !s_Paused && !s_LetterboxActive) {
        m_RunElapsedSec += s_GameDt;
    }

    m_PathUpdateAccumSec += s_RealDt;
    m_PollAccumulatorSec += s_RealDt;
    if (m_PollAccumulatorSec >= 0.08) {
        const double s_PolledDt = m_PollAccumulatorSec;
        m_PollAccumulatorSec = 0.0;
        UpdateCollectiblePositions();
        PollProbesAndEvaluate(s_PolledDt);
    }
}

void StealthHUD::UpdateMissionContext() {
    auto* s_Prog = SDK()->Globals()->KntGameProgressionManager;
    if (!s_Prog || !s_Prog->m_rCurrentCheckpointEntity) {
        m_InPlayableMission = false;
        m_IsTacSim = false;
        m_IsHub = false;
        m_ModeTag = "IDLE";
        m_MissionTitle.clear();
        m_CheckpointTitle.clear();
        return;
    }

    auto* s_Checkpoint = s_Prog->m_rCurrentCheckpointEntity.m_pInterfaceRef;
    const std::string s_CpName = SafeZStringToStd(s_Checkpoint->m_name);

    if (s_CpName == "Boot" || s_CpName == "MainMenu") {
        m_InPlayableMission = false;
        m_IsTacSim = false;
        m_IsHub = false;
        m_ModeTag = s_CpName == "Boot" ? "BOOT" : "MENU";
        m_MissionTitle.clear();
        m_CheckpointTitle.clear();
        return;
    }

    m_CheckpointTitle = SafeZStringToStd(s_Checkpoint->m_rawTitle);
    if (s_Checkpoint->m_pTitle.Exists()) {
        auto* s_TextLine = s_Checkpoint->m_pTitle.GetResource();
        if (s_TextLine && s_TextLine->m_pTextList.GetResourceData() != nullptr) {
            const ZString s_Loc = s_TextLine->GetText();
            if (!s_Loc.IsEmpty()) {
                m_CheckpointTitle = SafeZStringToStd(s_Loc);
            }
        }
    }
    if (m_CheckpointTitle.empty()) {
        m_CheckpointTitle = s_CpName;
    }

    auto* s_Mission = FindMissionForCheckpoint(s_Checkpoint);
    const auto s_TypeOpt = s_Mission ? FindMissionType(s_Mission) : std::nullopt;

    if (s_Mission) {
        m_MissionTitle = SafeZStringToStd(s_Mission->m_rawTitle);
        if (m_MissionTitle.empty()) {
            m_MissionTitle = SafeZStringToStd(s_Mission->m_codeName);
        }
    }
    else {
        m_MissionTitle.clear();
    }

    if (s_TypeOpt) {
        switch (*s_TypeOpt) {
        case EKntMissionType::Campaign:
            m_InPlayableMission = true;
            m_IsTacSim = false;
            m_IsHub = false;
            m_ModeTag = "CAMPAIGN";
            break;
        case EKntMissionType::Operation:
            m_InPlayableMission = true;
            m_IsTacSim = true;
            m_IsHub = false;
            m_ModeTag = "TACSIM OP";
            break;
        case EKntMissionType::Escalation:
            m_InPlayableMission = true;
            m_IsTacSim = true;
            m_IsHub = false;
            m_ModeTag = "TACSIM ESC";
            break;
        case EKntMissionType::Hub:
            m_InPlayableMission = false;
            m_IsTacSim = false;
            m_IsHub = true;
            m_ModeTag = "MI6 HUB";
            break;
        default:
            m_InPlayableMission = true;
            m_IsTacSim = false;
            m_IsHub = false;
            m_ModeTag = "MISSION";
            break;
        }
    }
    else {
        m_InPlayableMission = true;
        m_IsTacSim = false;
        m_IsHub = false;
        m_ModeTag = "MISSION";
    }
}

void StealthHUD::EnsureProbesSpawned() {
    m_NeedsProbeRespawn = false;
    m_ProbesInitialized = true;

    int s_ActiveCount = 0;
    for (auto& s_Probe : m_Probes) {
        if (s_Probe.m_SpawnAttempted) {
            if (!s_Probe.m_Disabled && s_Probe.m_Entity) {
                ++s_ActiveCount;
            }
            continue;
        }

        s_Probe.m_SpawnAttempted = true;
        s_Probe.m_Disabled = false;
        s_Probe.m_BoolIface = nullptr;
        s_Probe.m_IntIface = nullptr;
        s_Probe.m_FloatIface = nullptr;

        const ZRuntimeResourceID s_Rrid = ZRuntimeResourceID::FromString(s_Probe.m_ResourcePath);
        s_Probe.m_Entity = ZEntityRef::SpawnEntity(s_Rrid);

        if (!s_Probe.m_Entity) {
            s_Probe.m_Disabled = true;
            s_Probe.m_StatusText = "Not in scene/chunk";
            continue;
        }

        bool s_HasUnboundRef = false;
        s_Probe.m_PropertySummary = DescribeEntityProperties(s_Probe.m_Entity, s_HasUnboundRef);

        if (s_HasUnboundRef) {
            SDK()->Functions()->ZEntityManager_DeleteEntity->Call(SDK()->Globals()->EntityManager, s_Probe.m_Entity);
            s_Probe.m_Entity = {};
            s_Probe.m_Disabled = true;
            s_Probe.m_StatusText = "Needs ref prop";
            continue;
        }

        bool s_Bound = false;
        switch (s_Probe.m_ValueType) {
        case EProbeValueType::Bool:
            s_Probe.m_BoolIface = s_Probe.m_Entity.QueryInterface<IBoolValue>();
            s_Bound = s_Probe.m_BoolIface != nullptr;
            break;
        case EProbeValueType::Int:
            s_Probe.m_IntIface = s_Probe.m_Entity.QueryInterface<IIntValue>();
            s_Bound = s_Probe.m_IntIface != nullptr;
            break;
        case EProbeValueType::Float:
            s_Probe.m_FloatIface = s_Probe.m_Entity.QueryInterface<IFloatValue>();
            s_Bound = s_Probe.m_FloatIface != nullptr;
            break;
        }

        if (!s_Bound) {
            const std::string s_Ifaces = DescribeEntityInterfaces(s_Probe.m_Entity);
            SDK()->Functions()->ZEntityManager_DeleteEntity->Call(SDK()->Globals()->EntityManager, s_Probe.m_Entity);
            s_Probe.m_Entity = {};
            s_Probe.m_Disabled = true;
            s_Probe.m_StatusText = s_Ifaces.empty() ? "No value iface" : ("Ifaces: " + s_Ifaces);
            continue;
        }

        s_Probe.m_StatusText = "Active";
        if (s_Probe.m_Role == EProbeRole::LetterboxActive) {
            m_LetterboxEntity = s_Probe.m_Entity;
            m_LetterboxIface = s_Probe.m_BoolIface;
        }
        ++s_ActiveCount;
    }

    Logger::Info("[StealthHUD] Active engine probes: {}/{} (mode: {}).", s_ActiveCount, m_Probes.size(), m_ModeTag);
}

void StealthHUD::CleanupProbes() {
    auto* s_EntityMgr = (SDK() && SDK()->Globals()) ? SDK()->Globals()->EntityManager : nullptr;
    auto* s_DeleteFn = (SDK() && SDK()->Functions()) ? SDK()->Functions()->ZEntityManager_DeleteEntity : nullptr;

    m_LetterboxEntity = {};
    m_LetterboxIface = nullptr;
    m_LiveLetterboxActive.store(false, std::memory_order_release);
    m_LastLoggedCollectibleCount = static_cast<size_t>(-1);

    for (auto& s_Probe : m_Probes) {
        if (s_Probe.m_Entity && s_EntityMgr && s_DeleteFn) {
            s_DeleteFn->Call(s_EntityMgr, s_Probe.m_Entity);
        }
        s_Probe.m_Entity = {};
        s_Probe.m_BoolIface = nullptr;
        s_Probe.m_IntIface = nullptr;
        s_Probe.m_FloatIface = nullptr;
        s_Probe.m_SpawnAttempted = false;
        s_Probe.m_Disabled = false;
        s_Probe.m_StatusText = "Pending";
        s_Probe.m_BoolValue = false;
        s_Probe.m_IntValue = 0;
        s_Probe.m_FloatValue = 0.0f;
    }

    m_ProbesInitialized = false;
}

void StealthHUD::RescanCollectibles() {
    const auto s_ScanStart = std::chrono::steady_clock::now();
    m_TrackedCollectibles.clear();
    m_TrackedDoors.clear();

    auto* s_Sceneflow = SDK()->Globals()->GameSceneflowModule;
    auto* s_SceneCtx = s_Sceneflow ? s_Sceneflow->m_pEntitySceneContext : nullptr;
    if (!s_SceneCtx || !s_SceneCtx->m_pScene || !s_SceneCtx->m_SceneConfig || s_SceneCtx->m_SceneConfig->m_aMainBricks.size() == 0) {
        return;
    }

    auto* s_TypeReg = (SDK()->Globals()->TypeRegistry && *SDK()->Globals()->TypeRegistry) ? *SDK()->Globals()->TypeRegistry : nullptr;
    if (!s_TypeReg) {
        return;
    }

    const STypeID* s_TypeColUI = s_TypeReg->GetTypeID("ZInteractionUIProvider_Collectible");
    const STypeID* s_TypeUnlockCol = s_TypeReg->GetTypeID("ZCLUnlockCollectible");
    const STypeID* s_TypeIsUnlocked = s_TypeReg->GetTypeID("ZCLIsCollectibleUnlocked");
    const STypeID* s_TypeColNotif = s_TypeReg->GetTypeID("ZUITriggerCollectibleNotificationEntity");
    const STypeID* s_TypeColDef = s_TypeReg->GetTypeID("ZCollectibleDefinition");
    const STypeID* s_TypeDoor = s_TypeReg->GetTypeID("ZDoorEntity");
    const STypeID* s_TypeUIPromptBase = s_TypeReg->GetTypeID("ZUIPromptAspectBase");
    const STypeID* s_TypeInspectAspect = s_TypeReg->GetTypeID("ZInspectObjectAspect");
    const STypeID* s_TypeUnlockableUI = m_RadarIncludeUnlockables ? s_TypeReg->GetTypeID("ZInteractionUIProvider_Unlockable") : nullptr;

    static const uint32_t s_HashUiProvider = Hash::Crc32("m_uiProvider", 12);
    static const uint32_t s_HashPromptPosition = Hash::Crc32("m_promptPosition", 16);
    static const uint32_t s_HashInspectAnchor = Hash::Crc32("m_inspectAnchor", 15);
    static const uint32_t s_HashCanStart = Hash::Crc32("m_canStart", 10);

    auto s_ResolvePromptSpatial = [&](const ZEntityRef& p_PromptEnt, SVector3& p_OutPos, ZEntityRef* p_OutFallback) -> ZEntityRef {
        ZEntityRef s_PropRef{};
        if (TryReadEntityRefProperty(p_PromptEnt, s_HashPromptPosition, &s_PropRef)) {
            if (ZEntityRef s_Sp = FindBestSpatialEntity(s_PropRef, p_OutPos, p_OutFallback)) {
                return s_Sp;
            }
        }
        if (TryReadEntityRefProperty(p_PromptEnt, s_HashInspectAnchor, &s_PropRef)) {
            if (ZEntityRef s_Sp = FindBestSpatialEntity(s_PropRef, p_OutPos, p_OutFallback)) {
                return s_Sp;
            }
        }
        return FindBestSpatialEntity(p_PromptEnt, p_OutPos, p_OutFallback);
    };

    // 1) Build catalog lookup from global ZCollectibleDefinition entities (Cards_XX, Intel_XX, Memento_XX, Postcard_XX, Legacy_XX).
    struct CatalogInfo {
        std::string m_CatalogName;
        std::string m_TitleRaw;
        ECollectibleCategory m_Category = ECollectibleCategory::Other;
    };
    std::unordered_map<uintptr_t, CatalogInfo> s_CatalogByDef;

    if (SDK()->Globals()->EntityManager && s_TypeColDef) {
        for (const auto& s_Dyn : SDK()->Globals()->EntityManager->m_DynamicEntities) {
            ZEntityRef s_RootRef = s_Dyn.second.first;
            auto* s_Factory = s_Dyn.second.second.GetResource();
            if (!s_RootRef || !s_Factory) {
                continue;
            }
            IEntityBlueprintFactory* s_Bp = s_Factory->GetBlueprint();
            if (!s_Bp) {
                continue;
            }

            const auto s_SubCount = s_Bp->GetSubEntitiesCount();
            const bool s_IsTbp = s_Bp->IsTemplateEntityBlueprintFactory();
            const auto* s_Tbp = s_IsTbp ? reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_Bp)->m_pTemplateEntityBlueprint : nullptr;

            auto s_IndexDef = [&](const ZEntityRef& p_DefRef, const std::string& p_Name) {
                if (!p_DefRef || !p_DefRef.GetEntity() || !HasInterfaceTypeFast(p_DefRef->GetType(), s_TypeColDef)) {
                    return;
                }
                CatalogInfo s_Info;
                s_Info.m_CatalogName = p_Name;
                const char* s_RawPtr = nullptr;
                uint32_t s_RawLen = 0;
                // ZCollectibleDefinition::m_titleRaw verified at offset 0x38 in v1.4.1.0.
                if (SafeReadZStringViewAt(p_DefRef.GetEntity(), 0x38, &s_RawPtr, &s_RawLen)) {
                    s_Info.m_TitleRaw = SanitizeAsciiDisplay(std::string_view(s_RawPtr, s_RawLen));
                }
                s_Info.m_Category = ClassifyCollectible(s_Info.m_CatalogName, s_Info.m_TitleRaw, "", "");
                s_CatalogByDef[reinterpret_cast<uintptr_t>(p_DefRef.GetEntity())] = std::move(s_Info);
            };

            if (s_SubCount == 0) {
                std::string s_RootName;
                if (s_IsTbp) {
                    s_RootName = SafeZStringToStd(reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_Bp)->m_SourceResourceID);
                }
                s_IndexDef(s_RootRef, s_RootName);
            }
            else {
                for (uint64_t i = 0; i < s_SubCount && i < 64; ++i) {
                    ZEntityRef s_Sub = s_Bp->GetSubEntity(s_RootRef.m_pObj, static_cast<int>(i));
                    if (!s_Sub || !s_Sub.m_pObj || !s_Sub.GetEntity() || reinterpret_cast<int64_t>(*s_Sub.m_pObj) < 0 || !s_Sub->GetType()) {
                        continue;
                    }
                    std::string s_SubName;
                    if (s_Tbp && i < s_Tbp->subEntities.size()) {
                        s_SubName = SafeZStringToStd(s_Tbp->subEntities[i].entityName);
                    }
                    s_IndexDef(s_Sub, s_SubName);
                }
            }
        }
    }

    // 2) Full-scene fast STypeID BFS over DynamicBricks + DynamicEntities + MainBricks + SceneRoot.
    // Key visited expansions by (factoryPtr, entityPtr) so nested root-forwarding templates/aspects
    // whose root sub-entity shares the exact same pointer as the outer entity are ALWAYS expanded
    // (matches Editor/EntityTree.cpp).
    struct BfsNode {
        IEntityBlueprintFactory* m_Factory = nullptr;
        ZEntityRef m_Root;
        int32_t m_ParentNode = -1;
        int32_t m_IndexInParent = -1;
        const char* m_RootTag = nullptr;
    };

    std::vector<BfsNode> s_Nodes;
    s_Nodes.reserve(8192);
    std::unordered_set<BfsVisitKey, BfsVisitKeyHash> s_VisitedExpansions;
    s_VisitedExpansions.reserve(16384);

    auto s_EnqueueNode = [&](ZEntityType** p_Obj, IEntityBlueprintFactory* p_Bp, int32_t p_ParentNode, int32_t p_IdxInParent, const char* p_Tag) {
        if (!p_Obj || !p_Bp) {
            return;
        }
        ZEntityRef s_Ref(p_Obj);
        if (!s_Ref || !s_Ref.GetEntity() || !s_Ref->GetType()) {
            return;
        }
        const BfsVisitKey s_Key{reinterpret_cast<uintptr_t>(p_Bp), reinterpret_cast<uintptr_t>(s_Ref.GetEntity())};
        if (s_VisitedExpansions.insert(s_Key).second) {
            s_Nodes.push_back({p_Bp, s_Ref, p_ParentNode, p_IdxInParent, p_Tag});
        }
    };

    for (const auto& s_Brick : s_SceneCtx->m_aDynamicBrickEntities) {
        if (!s_Brick.second) {
            continue;
        }
        auto s_It = s_SceneCtx->m_aDynamicBrickBlueprintFactories.find(s_Brick.first);
        if (s_It != s_SceneCtx->m_aDynamicBrickBlueprintFactories.end() && s_It->second) {
            s_EnqueueNode(s_Brick.second, s_It->second, -1, -1, "DynamicBrick");
        }
    }

    std::vector<ZEntityRef> s_LeafDynamicRoots;
    if (SDK()->Globals()->EntityManager) {
        for (const auto& s_Dyn : SDK()->Globals()->EntityManager->m_DynamicEntities) {
            ZEntityRef s_RootRef = s_Dyn.second.first;
            auto* s_Factory = s_Dyn.second.second.GetResource();
            if (!s_RootRef || !s_RootRef.m_pObj || !s_RootRef.GetEntity() || !s_Factory) {
                continue;
            }
            if (IEntityBlueprintFactory* s_Bp = s_Factory->GetBlueprint()) {
                if (s_Bp->GetSubEntitiesCount() > 0) {
                    s_EnqueueNode(s_RootRef.m_pObj, s_Bp, -1, -1, "DynamicEntity");
                }
                else {
                    s_LeafDynamicRoots.push_back(s_RootRef);
                }
            }
        }
    }

    for (const auto& s_Brick : s_SceneCtx->m_SceneConfig->m_aMainBricks) {
        if (s_Brick.m_EntityType && s_Brick.m_BrickFactory) {
            s_EnqueueNode(s_Brick.m_EntityType, s_Brick.m_BrickFactory->GetBlueprint(), -1, -1, "MainBrick");
        }
    }

    auto s_ResolveSubName = [](IEntityBlueprintFactory* p_Bp, uint64_t p_Idx) -> std::string {
        if (!p_Bp) {
            return {};
        }
        if (p_Bp->IsTemplateEntityBlueprintFactory()) {
            const auto* s_Tbp = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(p_Bp)->m_pTemplateEntityBlueprint;
            if (s_Tbp && p_Idx < s_Tbp->subEntities.size()) {
                return SafeZStringToStd(s_Tbp->subEntities[p_Idx].entityName);
            }
        }
        else if (p_Bp->IsAspectEntityBlueprintFactory()) {
            const auto* s_Abp = reinterpret_cast<ZAspectEntityBlueprintFactory*>(p_Bp);
            if (p_Idx < s_Abp->m_aSubEntitiesLookUp.size()) {
                const uint32_t s_AspectIdx = s_Abp->m_aSubEntitiesLookUp[p_Idx].m_nAspectIdx;
                const uint32_t s_SubIdx = s_Abp->m_aSubEntitiesLookUp[p_Idx].m_nSubentityIdx;
                if (s_AspectIdx < s_Abp->m_blueprintResources.size()) {
                    const auto* s_AspTbp = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_Abp->m_blueprintResources[s_AspectIdx]);
                    if (s_AspTbp && s_AspTbp->IsTemplateEntityBlueprintFactory() && s_AspTbp->m_pTemplateEntityBlueprint
                        && s_SubIdx < s_AspTbp->m_pTemplateEntityBlueprint->subEntities.size()) {
                        return SafeZStringToStd(s_AspTbp->m_pTemplateEntityBlueprint->subEntities[s_SubIdx].entityName);
                    }
                }
            }
        }
        return {};
    };

    auto s_ResolveNodeParentName = [&](int32_t p_NodeIdx) -> std::string {
        int32_t s_Cur = p_NodeIdx;
        for (int s_Depth = 0; s_Depth < 8 && s_Cur >= 0 && static_cast<size_t>(s_Cur) < s_Nodes.size(); ++s_Depth) {
            const BfsNode& s_N = s_Nodes[static_cast<size_t>(s_Cur)];
            if (s_N.m_ParentNode >= 0 && s_N.m_IndexInParent >= 0) {
                std::string s_Name = s_ResolveSubName(s_Nodes[static_cast<size_t>(s_N.m_ParentNode)].m_Factory, static_cast<uint64_t>(s_N.m_IndexInParent));
                if (!s_Name.empty()) {
                    return s_Name;
                }
            }
            if (s_N.m_RootTag) {
                return s_N.m_RootTag;
            }
            s_Cur = s_N.m_ParentNode;
        }
        return "Scene";
    };

    auto s_TryReadDefRef = [&](const ZEntityRef& p_Ent, bool p_IsUnlock, bool p_IsIsUnlocked, bool p_IsNotif) -> ZEntityRef {
        int32_t s_ResIdx = -1;
        size_t s_Off = 0;
        if (p_IsUnlock) {
            s_Off = 0x18; // ZCLUnlockCollectible::m_collectible
        }
        else if (p_IsIsUnlocked) {
            s_Off = 0x20; // ZCLIsCollectibleUnlocked::m_collectible
        }
        else if (p_IsNotif) {
            s_Off = 0xF0; // ZUITriggerCollectibleNotificationEntity::m_collectible
        }
        else {
            return {};
        }
        if (SafeReadResourceIndexAt(p_Ent.GetEntity(), s_Off, &s_ResIdx) && s_ResIdx >= 0) {
            ZEntityRef s_DefRef{};
            if (SafeReadZEntityRefFromResource(s_ResIdx, &s_DefRef) && s_DefRef.GetEntity()) {
                return s_DefRef;
            }
        }
        return {};
    };

    struct PromptSpatialHit {
        ZEntityRef m_SpatialRef;
        SVector3 m_WorldPos{};
    };
    std::unordered_map<uintptr_t, PromptSpatialHit> s_PromptSpatialByUiProvider;
    std::unordered_map<uintptr_t, PromptSpatialHit> s_PromptSpatialByUnlockProbe;

    struct RawHit {
        int32_t m_NodeIdx = -1;
        int32_t m_SubIdx = -1;
        ZEntityRef m_Entity;
        bool m_HitColUI = false;
        bool m_HitUnlock = false;
        bool m_HitIsUnlocked = false;
        bool m_HitNotif = false;
        bool m_HitUnlockableUI = false;
    };

    std::vector<RawHit> s_RawHits;
    std::unordered_set<uintptr_t> s_SeenCollectiblePtrs;
    std::unordered_set<uintptr_t> s_SeenDoorPtrs;
    std::unordered_map<uintptr_t, ZEntityRef> s_UnlockedProbeByDef;
    constexpr size_t k_MaxVisited = 20000000;
    size_t s_Steps = 0;
    bool s_HitVisitCap = false;

    for (size_t s_Head = 0; s_Head < s_Nodes.size() && s_Steps < k_MaxVisited; ++s_Head) {
        IEntityBlueprintFactory* s_Factory = s_Nodes[s_Head].m_Factory;
        ZEntityRef s_Root = s_Nodes[s_Head].m_Root;
        if (!s_Root || !s_Factory) {
            continue;
        }

        const uint64_t s_SubCount = s_Factory->GetSubEntitiesCount();
        for (uint64_t i = 0; i < s_SubCount; ++i) {
            if (++s_Steps >= k_MaxVisited) {
                s_HitVisitCap = true;
                break;
            }

            ZEntityRef s_Sub{};
            IEntityBlueprintFactory* s_SubBp = nullptr;
            if (!SafeGetSubEntity(s_Factory, s_Root.m_pObj, static_cast<int>(i), &s_Sub, &s_SubBp)) {
                continue;
            }
            const auto* s_Type = s_Sub->GetType();
            if (!s_Type) {
                continue;
            }

            if (s_SubBp && s_SubBp->GetSubEntitiesCount() > 0) {
                s_EnqueueNode(s_Sub.m_pObj, s_SubBp, static_cast<int32_t>(s_Head), static_cast<int32_t>(i), nullptr);
            }

            const uintptr_t s_EntPtr = reinterpret_cast<uintptr_t>(s_Sub.GetEntity());

            // Track ZDoorEntity instances in the exact same BFS pass for live locked-door routing avoidance.
            if (s_TypeDoor && HasInterfaceTypeFast(s_Type, s_TypeDoor)) {
                if (s_SeenDoorPtrs.insert(s_EntPtr).second) {
                    SVector3 s_DoorPos{};
                    ZEntityRef s_DoorSp = FindBestSpatialEntity(s_Sub, s_DoorPos);
                    if (s_DoorSp) {
                        m_TrackedDoors.push_back({s_Type->m_nEntityID, s_Sub, s_DoorSp});
                    }
                }
            }

            // Index ZUIPromptAspectBase / ZInspectObjectAspect -> m_uiProvider / m_canStart spatial mappings
            // so non-spatial ZInteractionUIProvider_Collectible & inspectable collectibles always resolve their 3D prompt anchor.
            if ((s_TypeUIPromptBase && HasInterfaceTypeFast(s_Type, s_TypeUIPromptBase))
                || (s_TypeInspectAspect && HasInterfaceTypeFast(s_Type, s_TypeInspectAspect))) {
                ZEntityRef s_UiProvRef{};
                if (TryReadEntityRefProperty(s_Sub, s_HashUiProvider, &s_UiProvRef) && s_UiProvRef.GetEntity() && s_UiProvRef->GetType()) {
                    const auto* s_UiType = s_UiProvRef->GetType();
                    if (HasInterfaceTypeFast(s_UiType, s_TypeColUI)
                        || (s_TypeUnlockableUI && HasInterfaceTypeFast(s_UiType, s_TypeUnlockableUI))) {
                        SVector3 s_PromptPos{};
                        if (ZEntityRef s_PromptSp = s_ResolvePromptSpatial(s_Sub, s_PromptPos, nullptr)) {
                            s_PromptSpatialByUiProvider.try_emplace(
                                reinterpret_cast<uintptr_t>(s_UiProvRef.GetEntity()), PromptSpatialHit{s_PromptSp, s_PromptPos}
                            );
                        }
                    }
                }
                ZEntityRef s_CanStartRef{};
                if (TryReadEntityRefProperty(s_Sub, s_HashCanStart, &s_CanStartRef) && s_CanStartRef.GetEntity() && s_CanStartRef->GetType()) {
                    if (HasInterfaceTypeFast(s_CanStartRef->GetType(), s_TypeIsUnlocked)) {
                        SVector3 s_PromptPos{};
                        if (ZEntityRef s_PromptSp = s_ResolvePromptSpatial(s_Sub, s_PromptPos, nullptr)) {
                            s_PromptSpatialByUnlockProbe.try_emplace(
                                reinterpret_cast<uintptr_t>(s_CanStartRef.GetEntity()), PromptSpatialHit{s_PromptSp, s_PromptPos}
                            );
                        }
                    }
                }
            }

            // Ultra-fast STypeID pointer check (0 heap allocations for the 99.99% non-collectible nodes).
            const bool s_HitColUI = HasInterfaceTypeFast(s_Type, s_TypeColUI);
            const bool s_HitUnlock = HasInterfaceTypeFast(s_Type, s_TypeUnlockCol);
            const bool s_HitIsUnlocked = HasInterfaceTypeFast(s_Type, s_TypeIsUnlocked);
            const bool s_HitNotif = HasInterfaceTypeFast(s_Type, s_TypeColNotif);
            const bool s_HitUnlockableUI = s_TypeUnlockableUI && HasInterfaceTypeFast(s_Type, s_TypeUnlockableUI);

            if (!s_HitColUI && !s_HitUnlock && !s_HitIsUnlocked && !s_HitNotif && !s_HitUnlockableUI) {
                continue;
            }

            if (s_SeenCollectiblePtrs.insert(s_EntPtr).second) {
                s_RawHits.push_back({
                    static_cast<int32_t>(s_Head), static_cast<int32_t>(i), s_Sub,
                    s_HitColUI, s_HitUnlock, s_HitIsUnlocked, s_HitNotif, s_HitUnlockableUI
                });
            }
        }
    }

    // Also inspect leaf dynamic entities (subCount == 0).
    for (const auto& s_Leaf : s_LeafDynamicRoots) {
        if (!s_Leaf || !s_Leaf.m_pObj || !s_Leaf.GetEntity() || reinterpret_cast<int64_t>(*s_Leaf.m_pObj) < 0) {
            continue;
        }
        const auto* s_Type = s_Leaf->GetType();
        if (!s_Type) {
            continue;
        }
        const bool s_HitColUI = HasInterfaceTypeFast(s_Type, s_TypeColUI);
        const bool s_HitUnlock = HasInterfaceTypeFast(s_Type, s_TypeUnlockCol);
        const bool s_HitIsUnlocked = HasInterfaceTypeFast(s_Type, s_TypeIsUnlocked);
        const bool s_HitNotif = HasInterfaceTypeFast(s_Type, s_TypeColNotif);
        const bool s_HitUnlockableUI = s_TypeUnlockableUI && HasInterfaceTypeFast(s_Type, s_TypeUnlockableUI);
        if (!s_HitColUI && !s_HitUnlock && !s_HitIsUnlocked && !s_HitNotif && !s_HitUnlockableUI) {
            continue;
        }
        const uintptr_t s_EntPtr = reinterpret_cast<uintptr_t>(s_Leaf.GetEntity());
        if (s_SeenCollectiblePtrs.insert(s_EntPtr).second) {
            s_RawHits.push_back({-1, -1, s_Leaf, s_HitColUI, s_HitUnlock, s_HitIsUnlocked, s_HitNotif, s_HitUnlockableUI});
        }
    }

    // 3) Resolve metadata + 3D spatial anchor for every collectible hit via:
    //    (a) ZUIPromptAspectBase -> m_uiProvider / m_canStart prompt anchor (Priority 4)
    //    (b) Direct self / ancestor / owner / prefab child spatial (Priority 3 for ColUI, 2 for logic)
    //    (c) Small prefab sibling scan (<= 128 sub-entities for spatial, <= 2048 for metadata)
    //    (d) Exact STemplateEntityBlueprint::pinConnections / pinConnectionOverrides graph trace
    //        across up to 4 ancestor template levels (catches inspectables like Pirate Grillz wired purely by pins!)
    std::vector<TrackedCollectible> s_RawFound;
    s_RawFound.reserve(s_RawHits.size());
    size_t s_SkippedNonSpatial = 0;

    for (const auto& s_Hit : s_RawHits) {
        const ZEntityRef& s_Sub = s_Hit.m_Entity;
        if (!s_Sub || !s_Sub.m_pObj || !s_Sub.GetEntity() || !s_Sub->GetType()) {
            continue;
        }
        const auto* s_Type = s_Sub->GetType();
        const uintptr_t s_EntPtr = reinterpret_cast<uintptr_t>(s_Sub.GetEntity());
        const bool s_HasParentNode = s_Hit.m_NodeIdx >= 0 && static_cast<size_t>(s_Hit.m_NodeIdx) < s_Nodes.size();
        IEntityBlueprintFactory* s_ParentFactory = s_HasParentNode ? s_Nodes[static_cast<size_t>(s_Hit.m_NodeIdx)].m_Factory : nullptr;
        ZEntityRef s_ParentRoot = s_HasParentNode ? s_Nodes[static_cast<size_t>(s_Hit.m_NodeIdx)].m_Root : ZEntityRef{};
        const uint64_t s_SubCount = s_ParentFactory ? s_ParentFactory->GetSubEntitiesCount() : 0;
        IEntityBlueprintFactory* s_SubBp = (s_ParentFactory && s_Hit.m_SubIdx >= 0) ? s_ParentFactory->GetSubEntityBlueprint(s_Hit.m_SubIdx) : nullptr;

        ZEntityRef s_UnlockedProbeRef = s_Hit.m_HitIsUnlocked ? s_Sub : ZEntityRef{};
        ZEntityRef s_DefRef = s_TryReadDefRef(s_Sub, s_Hit.m_HitUnlock, s_Hit.m_HitIsUnlocked, s_Hit.m_HitNotif);
        TInterfaceRef<IBoolValue> s_InteractedRef{};

        if (s_UnlockedProbeRef && s_DefRef && s_DefRef.GetEntity()) {
            s_UnlockedProbeByDef.try_emplace(reinterpret_cast<uintptr_t>(s_DefRef.GetEntity()), s_UnlockedProbeRef);
        }

        // ZInteractionUIProvider_Collectible::m_hasInteracted verified at offset 0x118 in v1.4.1.0.
        if (s_Hit.m_HitColUI && SafeReadBoolInterfaceRefAt(s_Sub.GetEntity(), 0x118, &s_InteractedRef)) {
            ZEntityRef s_InteractedEnt{};
            if (SafeInterfaceRefToEntityRef(s_InteractedRef, &s_InteractedEnt) && s_InteractedEnt.GetEntity()) {
                if (!s_DefRef && HasInterfaceTypeFast(s_InteractedEnt->GetType(), s_TypeIsUnlocked)) {
                    s_DefRef = s_TryReadDefRef(s_InteractedEnt, false, true, false);
                }
                if (!s_UnlockedProbeRef && HasInterfaceTypeFast(s_InteractedEnt->GetType(), s_TypeIsUnlocked)) {
                    s_UnlockedProbeRef = s_InteractedEnt;
                }
            }
        }

        SVector3 s_WorldPos{};
        ZEntityRef s_OriginFallback{};
        ZEntityRef s_SpatialRef{};
        int s_SpatialPriority = 0;
        const char* s_SpatialSource = "none";

        auto s_ConsiderSpatial = [&](const ZEntityRef& p_Sp, const SVector3& p_Pos, int p_Priority, const char* p_Src) {
            if (p_Sp && p_Priority > s_SpatialPriority) {
                s_SpatialRef = p_Sp;
                s_WorldPos = p_Pos;
                s_SpatialPriority = p_Priority;
                s_SpatialSource = p_Src;
            }
        };

        // (a) Prompt aspect mapping indexed during BFS (highest precision: exact UI prompt / inspect anchor).
        if (auto s_It = s_PromptSpatialByUiProvider.find(s_EntPtr); s_It != s_PromptSpatialByUiProvider.end()) {
            s_ConsiderSpatial(s_It->second.m_SpatialRef, s_It->second.m_WorldPos, 4, "prompt-ui");
        }
        if (s_UnlockedProbeRef && s_UnlockedProbeRef.GetEntity()) {
            if (auto s_It = s_PromptSpatialByUnlockProbe.find(reinterpret_cast<uintptr_t>(s_UnlockedProbeRef.GetEntity()));
                s_It != s_PromptSpatialByUnlockProbe.end()) {
                s_ConsiderSpatial(s_It->second.m_SpatialRef, s_It->second.m_WorldPos, 4, "prompt-canstart");
            }
        }

        // (b) Direct spatial on self -> logical parents -> owner -> prefab root -> sub-children.
        if (s_SpatialPriority < 3) {
            SVector3 s_Pos{};
            if (ZEntityRef s_Sp = FindBestSpatialEntity(s_Sub, s_Pos, &s_OriginFallback)) {
                s_ConsiderSpatial(s_Sp, s_Pos, s_Hit.m_HitColUI ? 3 : 2, "direct");
            }
            else if (s_ParentRoot && s_SubCount <= 256) {
                if (ZEntityRef s_RootSp = FindBestSpatialEntity(s_ParentRoot, s_Pos, &s_OriginFallback)) {
                    s_ConsiderSpatial(s_RootSp, s_Pos, s_Hit.m_HitColUI ? 3 : 2, "root");
                }
            }
            if (s_SpatialPriority < 2 && s_SubBp) {
                if (ZEntityRef s_ChildSp = FindChildSpatialEntity(s_SubBp, s_Sub, s_Pos, &s_OriginFallback, 96)) {
                    s_ConsiderSpatial(s_ChildSp, s_Pos, 2, "child");
                }
            }
        }

        // (c) Sibling inspection: metadata up to 2048 siblings, prompt-aspect / generic spatial only inside compact prefabs (<= 128 siblings)
        // so we never accidentally latch onto an unrelated spatial prop in a massive brick.
        if (s_ParentFactory && s_ParentRoot && s_SubCount > 0 && s_SubCount <= 2048
            && (s_SpatialPriority < 3 || !s_UnlockedProbeRef || !s_DefRef || !s_InteractedRef.m_pInterfaceRef)) {
            const bool s_AllowGenericSiblingSpatial = (s_SubCount <= 128);
            for (uint64_t j = 0; j < s_SubCount; ++j) {
                if (static_cast<int32_t>(j) == s_Hit.m_SubIdx) {
                    continue;
                }
                ZEntityRef s_Sib = s_ParentFactory->GetSubEntity(s_ParentRoot.m_pObj, static_cast<int>(j));
                if (!s_Sib || !s_Sib.m_pObj || !s_Sib.GetEntity() || reinterpret_cast<int64_t>(*s_Sib.m_pObj) < 0 || !s_Sib->GetType()) {
                    continue;
                }
                const auto* s_SibType = s_Sib->GetType();
                if (!s_UnlockedProbeRef && HasInterfaceTypeFast(s_SibType, s_TypeIsUnlocked)) {
                    s_UnlockedProbeRef = s_Sib;
                }
                if (!s_InteractedRef.m_pInterfaceRef && HasInterfaceTypeFast(s_SibType, s_TypeColUI)) {
                    SafeReadBoolInterfaceRefAt(s_Sib.GetEntity(), 0x118, &s_InteractedRef);
                }
                if (!s_DefRef) {
                    const bool s_SibUnlock = HasInterfaceTypeFast(s_SibType, s_TypeUnlockCol);
                    const bool s_SibIsUnl = HasInterfaceTypeFast(s_SibType, s_TypeIsUnlocked);
                    const bool s_SibNotif = HasInterfaceTypeFast(s_SibType, s_TypeColNotif);
                    if (s_SibUnlock || s_SibIsUnl || s_SibNotif) {
                        s_DefRef = s_TryReadDefRef(s_Sib, s_SibUnlock, s_SibIsUnl, s_SibNotif);
                    }
                }
                if (s_AllowGenericSiblingSpatial && s_SpatialPriority < 3) {
                    if ((s_TypeUIPromptBase && HasInterfaceTypeFast(s_SibType, s_TypeUIPromptBase))
                        || (s_TypeInspectAspect && HasInterfaceTypeFast(s_SibType, s_TypeInspectAspect))) {
                        SVector3 s_Pos{};
                        if (ZEntityRef s_Sp = s_ResolvePromptSpatial(s_Sib, s_Pos, &s_OriginFallback)) {
                            s_ConsiderSpatial(s_Sp, s_Pos, 3, "sibling-prompt");
                        }
                    }
                    else if (s_SpatialPriority < 2) {
                        if (auto* s_SibSp = s_Sib.QueryInterface<ZSpatialEntity>()) {
                            SVector3 s_Pos{};
                            if (SafeReadSpatialPos(s_SibSp, &s_Pos)) {
                                if (IsReasonableWorldPos(s_Pos)) {
                                    s_ConsiderSpatial(s_Sib, s_Pos, 2, "sibling");
                                }
                                else if (!s_OriginFallback) {
                                    s_OriginFallback = s_Sib;
                                }
                            }
                        }
                    }
                }
            }
        }

        // (d) Exact STemplateEntityBlueprint pin graph tracing across up to 4 ancestor template levels.
        // Follows pinConnections + local pinConnectionOverrides to locate the exact 3D interactable / prompt
        // driving ZCLUnlockCollectible / ZCLIsCollectibleUnlocked (even in huge 5000+ entity bricks!).
        if (s_HasParentNode && (s_SpatialPriority < 3 || !s_DefRef || !s_UnlockedProbeRef || !s_InteractedRef.m_pInterfaceRef)) {
            int32_t s_CurNodeIdx = s_Hit.m_NodeIdx;
            int32_t s_StartSubIdx = s_Hit.m_SubIdx;

            for (int s_UpLevel = 0; s_UpLevel < 4 && s_CurNodeIdx >= 0 && s_StartSubIdx >= 0; ++s_UpLevel) {
                const BfsNode& s_CurNode = s_Nodes[static_cast<size_t>(s_CurNodeIdx)];
                if (s_CurNode.m_Factory && s_CurNode.m_Factory->IsTemplateEntityBlueprintFactory()) {
                    const auto* s_Tbp = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_CurNode.m_Factory)->m_pTemplateEntityBlueprint;
                    const uint64_t s_LvlSubCount = s_CurNode.m_Factory->GetSubEntitiesCount();
                    size_t s_PinCount = 0;
                    size_t s_OvCount = 0;
                    const bool s_PinsOk = SafeGetTemplatePinCounts(s_Tbp, &s_PinCount, &s_OvCount);

                    if (s_PinsOk && (s_PinCount > 0 || s_OvCount > 0)) {
                        std::queue<std::pair<int32_t, int>> s_PinQ;
                        std::unordered_set<int32_t> s_PinVisited;
                        s_PinQ.push({s_StartSubIdx, 0});
                        s_PinVisited.insert(s_StartSubIdx);

                        while (!s_PinQ.empty() && s_PinVisited.size() < 64) {
                            auto [s_CurSub, s_Depth] = s_PinQ.front();
                            s_PinQ.pop();
                            if (s_Depth >= 5) {
                                continue;
                            }

                            auto s_VisitNeighbor = [&](int32_t p_NbrIdx) {
                                if (p_NbrIdx < 0 || static_cast<uint64_t>(p_NbrIdx) >= s_LvlSubCount) {
                                    return;
                                }
                                if (!s_PinVisited.insert(p_NbrIdx).second) {
                                    return;
                                }

                                ZEntityRef s_Nbr{};
                                IEntityBlueprintFactory* s_NbrBp = nullptr;
                                if (!SafeGetSubEntity(s_CurNode.m_Factory, s_CurNode.m_Root.m_pObj, p_NbrIdx, &s_Nbr, &s_NbrBp)) {
                                    return;
                                }
                                const auto* s_NbrType = s_Nbr->GetType();

                                // Harvest collectible metadata across pin-connected nodes too.
                                if (!s_UnlockedProbeRef && HasInterfaceTypeFast(s_NbrType, s_TypeIsUnlocked)) {
                                    s_UnlockedProbeRef = s_Nbr;
                                }
                                if (!s_InteractedRef.m_pInterfaceRef && HasInterfaceTypeFast(s_NbrType, s_TypeColUI)) {
                                    SafeReadBoolInterfaceRefAt(s_Nbr.GetEntity(), 0x118, &s_InteractedRef);
                                }
                                if (!s_DefRef) {
                                    const bool s_NU = HasInterfaceTypeFast(s_NbrType, s_TypeUnlockCol);
                                    const bool s_NI = HasInterfaceTypeFast(s_NbrType, s_TypeIsUnlocked);
                                    const bool s_NN = HasInterfaceTypeFast(s_NbrType, s_TypeColNotif);
                                    if (s_NU || s_NI || s_NN) {
                                        s_DefRef = s_TryReadDefRef(s_Nbr, s_NU, s_NI, s_NN);
                                    }
                                }

                                // Check if this pin-connected node carries an exact prompt/inspect spatial or direct 3D spatial.
                                const bool s_IsPrompt = (s_TypeUIPromptBase && HasInterfaceTypeFast(s_NbrType, s_TypeUIPromptBase))
                                                        || (s_TypeInspectAspect && HasInterfaceTypeFast(s_NbrType, s_TypeInspectAspect));
                                if (s_IsPrompt) {
                                    SVector3 s_Pos{};
                                    if (ZEntityRef s_Sp = s_ResolvePromptSpatial(s_Nbr, s_Pos, &s_OriginFallback)) {
                                        s_ConsiderSpatial(s_Sp, s_Pos, 4, "pin-prompt");
                                    }
                                }
                                else if (HasInterfaceTypeFast(s_NbrType, s_TypeColUI)) {
                                    const uintptr_t s_NbrPtr = reinterpret_cast<uintptr_t>(s_Nbr.GetEntity());
                                    if (auto s_It = s_PromptSpatialByUiProvider.find(s_NbrPtr); s_It != s_PromptSpatialByUiProvider.end()) {
                                        s_ConsiderSpatial(s_It->second.m_SpatialRef, s_It->second.m_WorldPos, 4, "pin-colui");
                                    }
                                    else {
                                        SVector3 s_Pos{};
                                        if (ZEntityRef s_Sp = FindBestSpatialEntity(s_Nbr, s_Pos, &s_OriginFallback)) {
                                            s_ConsiderSpatial(s_Sp, s_Pos, 3, "pin-colui");
                                        }
                                    }
                                }
                                else if (s_SpatialPriority < 3) {
                                    SVector3 s_Pos{};
                                    ZEntityRef s_Sp = FindBestSpatialEntity(s_Nbr, s_Pos, &s_OriginFallback);
                                    if (!s_Sp && s_NbrBp) {
                                        s_Sp = FindChildSpatialEntity(s_NbrBp, s_Nbr, s_Pos, &s_OriginFallback, 96);
                                    }
                                    if (s_Sp) {
                                        // Only adopt spatial from a direct neighbor or close hop; prefer prompt aspects if found later.
                                        s_ConsiderSpatial(s_Sp, s_Pos, (s_Depth <= 1) ? 3 : 2, "pin-spatial");
                                    }
                                }

                                s_PinQ.push({p_NbrIdx, s_Depth + 1});
                            };

                            for (size_t p = 0; p < s_PinCount; ++p) {
                                int32_t s_From = -1, s_To = -1;
                                if (!SafeReadPinConnection(s_Tbp, p, &s_From, &s_To)) {
                                    break;
                                }
                                if (s_To == s_CurSub) {
                                    s_VisitNeighbor(s_From);
                                }
                                else if (s_From == s_CurSub) {
                                    s_VisitNeighbor(s_To);
                                }
                            }

                            for (size_t p = 0; p < s_OvCount; ++p) {
                                int32_t s_FromIdx = -1, s_FromExt = -1, s_ToIdx = -1, s_ToExt = -1;
                                if (!SafeReadPinOverride(s_Tbp, p, &s_FromIdx, &s_FromExt, &s_ToIdx, &s_ToExt)) {
                                    break;
                                }
                                if (s_FromExt == -1 && s_ToExt == -1) {
                                    if (s_ToIdx == s_CurSub) {
                                        s_VisitNeighbor(s_FromIdx);
                                    }
                                    else if (s_FromIdx == s_CurSub) {
                                        s_VisitNeighbor(s_ToIdx);
                                    }
                                }
                            }
                        }
                    }
                }

                if (s_SpatialPriority >= 3 && s_DefRef && s_UnlockedProbeRef) {
                    break;
                }
                s_StartSubIdx = s_CurNode.m_IndexInParent;
                s_CurNodeIdx = s_CurNode.m_ParentNode;
            }
        }

        // Re-check prompt-canstart after sibling/pin tracing may have discovered s_UnlockedProbeRef.
        if (s_UnlockedProbeRef && s_UnlockedProbeRef.GetEntity()) {
            if (s_DefRef && s_DefRef.GetEntity()) {
                s_UnlockedProbeByDef.try_emplace(reinterpret_cast<uintptr_t>(s_DefRef.GetEntity()), s_UnlockedProbeRef);
            }
            if (auto s_It = s_PromptSpatialByUnlockProbe.find(reinterpret_cast<uintptr_t>(s_UnlockedProbeRef.GetEntity()));
                s_It != s_PromptSpatialByUnlockProbe.end()) {
                s_ConsiderSpatial(s_It->second.m_SpatialRef, s_It->second.m_WorldPos, 4, "prompt-canstart");
            }
        }

        const bool s_HasValidPos = static_cast<bool>(s_SpatialRef);
        if (!s_SpatialRef && s_OriginFallback && (s_DefRef || s_Hit.m_HitColUI)) {
            // Keep unplaced (0,0,0) safe/container collectible so UpdateCollectiblePositions activates it once positioned.
            s_SpatialRef = s_OriginFallback;
            s_WorldPos = SVector3(0.0f, 0.0f, 0.0f);
            s_SpatialSource = "origin-fallback";
        }

        if (!s_SpatialRef) {
            ++s_SkippedNonSpatial;
            if (s_DefRef && s_DefRef.GetEntity()) {
                const uintptr_t s_Dk = reinterpret_cast<uintptr_t>(s_DefRef.GetEntity());
                auto s_CatIt = s_CatalogByDef.find(s_Dk);
                const std::string s_Title = (s_CatIt != s_CatalogByDef.end() && !s_CatIt->second.m_TitleRaw.empty())
                                                ? s_CatIt->second.m_TitleRaw
                                                : (s_CatIt != s_CatalogByDef.end() ? s_CatIt->second.m_CatalogName : "?");
                Logger::Info(
                    "[StealthHUD]   [NON-SPATIAL] '{}' ifaces='{}' parent='{}' subCount={}",
                    s_Title, DescribeEntityInterfaces(s_Sub),
                    s_HasParentNode ? s_ResolveNodeParentName(s_Hit.m_NodeIdx) : "LeafDynamic",
                    s_SubCount
                );
            }
            continue;
        }

        TrackedCollectible s_Col;
        s_Col.m_EntityId = s_Type->m_nEntityID;
        s_Col.m_EntityPtr = s_EntPtr;
        s_Col.m_UnlockedProbePtr = (s_UnlockedProbeRef && s_UnlockedProbeRef.GetEntity())
                                       ? reinterpret_cast<uintptr_t>(s_UnlockedProbeRef.GetEntity())
                                       : 0;
        s_Col.m_Entity = s_Sub;
        s_Col.m_SpatialEntityRef = s_SpatialRef;
        s_Col.m_WorldPos = s_WorldPos;
        s_Col.m_HasSpatial = s_HasValidPos;
        s_Col.m_SpatialPriority = s_HasValidPos ? s_SpatialPriority : 0;
        s_Col.m_SpatialSource = s_SpatialSource;
        s_Col.m_ParentName = s_HasParentNode ? s_ResolveNodeParentName(s_Hit.m_NodeIdx) : "DynamicEntity";
        s_Col.m_Name = (s_ParentFactory && s_Hit.m_SubIdx >= 0) ? s_ResolveSubName(s_ParentFactory, static_cast<uint64_t>(s_Hit.m_SubIdx)) : "";
        if (s_Col.m_Name.empty()) {
            s_Col.m_Name = "(unnamed)";
        }
        if (s_ParentFactory && s_ParentFactory->IsTemplateEntityBlueprintFactory()) {
            s_Col.m_BlueprintSource = SafeZStringToStd(reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_ParentFactory)->m_SourceResourceID);
        }
        s_Col.m_Interfaces = DescribeEntityInterfaces(s_Sub);

        if (s_UnlockedProbeRef) {
            if (auto* s_BoolIface = s_UnlockedProbeRef.QueryInterface<IBoolValue>()) {
                bool s_Unlocked = false;
                if (SafeReadBool(s_BoolIface, &s_Unlocked)) {
                    s_Col.m_UnlockedProbeEntity = s_UnlockedProbeRef;
                    s_Col.m_UnlockedIface = s_BoolIface;
                    s_Col.m_HasUnlockedProbe = true;
                    s_Col.m_IsUnlocked = s_Unlocked;
                }
            }
        }

        if (SafeIsInterfaceRefValid(s_InteractedRef)) {
            bool s_Interacted = false;
            if (SafeReadBool(s_InteractedRef.m_pInterfaceRef, &s_Interacted)) {
                s_Col.m_InteractedRef = s_InteractedRef;
                s_Col.m_HasInteractedProbe = true;
                s_Col.m_HasInteracted = s_Interacted;
            }
        }

        if (s_DefRef && s_DefRef.GetEntity()) {
            s_Col.m_DefinitionKey = reinterpret_cast<uintptr_t>(s_DefRef.GetEntity());
            auto s_CatIt = s_CatalogByDef.find(s_Col.m_DefinitionKey);
            if (s_CatIt != s_CatalogByDef.end()) {
                s_Col.m_Category = s_CatIt->second.m_Category;
                if (!s_CatIt->second.m_TitleRaw.empty()) {
                    s_Col.m_DisplayTitle = s_CatIt->second.m_TitleRaw;
                }
                else {
                    s_Col.m_DisplayTitle = s_CatIt->second.m_CatalogName;
                }
            }
            else {
                const char* s_RawPtr = nullptr;
                uint32_t s_RawLen = 0;
                if (SafeReadZStringViewAt(s_DefRef.GetEntity(), 0x38, &s_RawPtr, &s_RawLen)) {
                    s_Col.m_DisplayTitle = SanitizeAsciiDisplay(std::string_view(s_RawPtr, s_RawLen));
                }
            }
        }

        if (s_Col.m_Category == ECollectibleCategory::Other) {
            s_Col.m_Category = ClassifyCollectible(
                s_Col.m_Name + " " + s_Col.m_DisplayTitle, s_Col.m_ParentName + " " + s_Col.m_BlueprintSource, s_Col.m_Interfaces, ""
            );
        }

        s_Col.m_EntityFlags = s_Sub->m_nEntityFlags;
        const bool s_Activated = (s_Col.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_ACTIVATED)) != 0;
        const bool s_PreDeleted = (s_Col.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_PREDELETED)) != 0;
        s_Col.m_IsActive = s_Activated && !s_PreDeleted;

        s_RawFound.push_back(std::move(s_Col));
    }

    // 4) Deduplicate markers belonging to the same collectible prefab:
    //    - NEVER merge two distinct non-zero definitions!
    //    - ONLY merge by proximity when BOTH entries have valid 3D positions (prevents (0,0,0) collapse)!
    //    - ALWAYS upgrade m_SpatialEntityRef / m_WorldPos / m_HasSpatial when a merged candidate has a real or higher-priority 3D anchor!
    for (auto& s_Cand : s_RawFound) {
        bool s_Merged = false;
        for (auto& s_Existing : m_TrackedCollectibles) {
            if (s_Cand.m_DefinitionKey != 0 && s_Existing.m_DefinitionKey != 0 && s_Cand.m_DefinitionKey != s_Existing.m_DefinitionKey) {
                continue;
            }
            const bool s_SameDef = s_Cand.m_DefinitionKey != 0 && s_Cand.m_DefinitionKey == s_Existing.m_DefinitionKey;
            const bool s_Close = s_Existing.m_HasSpatial && s_Cand.m_HasSpatial
                                 && Distance3D(s_Existing.m_WorldPos, s_Cand.m_WorldPos) < 1.5f;
            if (s_SameDef || s_Close) {
                if (s_Cand.m_HasSpatial && (!s_Existing.m_HasSpatial || s_Cand.m_SpatialPriority > s_Existing.m_SpatialPriority)) {
                    s_Existing.m_SpatialEntityRef = s_Cand.m_SpatialEntityRef;
                    s_Existing.m_WorldPos = s_Cand.m_WorldPos;
                    s_Existing.m_HasSpatial = true;
                    s_Existing.m_SpatialPriority = s_Cand.m_SpatialPriority;
                    s_Existing.m_SpatialSource = s_Cand.m_SpatialSource;
                }
                else if (!s_Existing.m_SpatialEntityRef && s_Cand.m_SpatialEntityRef) {
                    s_Existing.m_SpatialEntityRef = s_Cand.m_SpatialEntityRef;
                }

                if (s_Existing.m_Category == ECollectibleCategory::Other && s_Cand.m_Category != ECollectibleCategory::Other) {
                    s_Existing.m_Category = s_Cand.m_Category;
                }
                if (s_Existing.m_DisplayTitle.empty() && !s_Cand.m_DisplayTitle.empty()) {
                    s_Existing.m_DisplayTitle = s_Cand.m_DisplayTitle;
                }
                if (s_Existing.m_DefinitionKey == 0 && s_Cand.m_DefinitionKey != 0) {
                    s_Existing.m_DefinitionKey = s_Cand.m_DefinitionKey;
                }
                if (!s_Existing.m_HasUnlockedProbe && s_Cand.m_HasUnlockedProbe) {
                    s_Existing.m_UnlockedProbeEntity = s_Cand.m_UnlockedProbeEntity;
                    s_Existing.m_UnlockedProbePtr = s_Cand.m_UnlockedProbePtr;
                    s_Existing.m_UnlockedIface = s_Cand.m_UnlockedIface;
                    s_Existing.m_HasUnlockedProbe = true;
                    s_Existing.m_IsUnlocked = s_Cand.m_IsUnlocked;
                }
                if (!s_Existing.m_HasInteractedProbe && s_Cand.m_HasInteractedProbe) {
                    s_Existing.m_InteractedRef = s_Cand.m_InteractedRef;
                    s_Existing.m_HasInteractedProbe = true;
                    s_Existing.m_HasInteracted = s_Cand.m_HasInteracted;
                }
                if (s_Cand.m_Interfaces.find("ZInteractionUIProvider_Collectible") != std::string::npos
                    && s_Existing.m_Interfaces.find("ZInteractionUIProvider_Collectible") == std::string::npos) {
                    s_Existing.m_Entity = s_Cand.m_Entity;
                    s_Existing.m_EntityId = s_Cand.m_EntityId;
                    s_Existing.m_EntityPtr = s_Cand.m_EntityPtr;
                    s_Existing.m_EntityFlags = s_Cand.m_EntityFlags;
                    s_Existing.m_IsActive = s_Cand.m_IsActive;
                    s_Existing.m_Interfaces = s_Cand.m_Interfaces + " + " + s_Existing.m_Interfaces;
                }
                s_Merged = true;
                break;
            }
        }
        if (!s_Merged) {
            m_TrackedCollectibles.push_back(std::move(s_Cand));
        }
    }

    // 5) Cross-link any global/non-spatial ZCLIsCollectibleUnlocked probe onto matching tracked collectibles by definition key.
    for (auto& s_Col : m_TrackedCollectibles) {
        if (!s_Col.m_HasUnlockedProbe && s_Col.m_DefinitionKey != 0) {
            auto s_It = s_UnlockedProbeByDef.find(s_Col.m_DefinitionKey);
            if (s_It != s_UnlockedProbeByDef.end() && s_It->second && s_It->second.IsValid()) {
                if (auto* s_BoolIface = s_It->second.QueryInterface<IBoolValue>()) {
                    bool s_Unlocked = false;
                    if (SafeReadBool(s_BoolIface, &s_Unlocked)) {
                        s_Col.m_UnlockedProbeEntity = s_It->second;
                        s_Col.m_UnlockedProbePtr = reinterpret_cast<uintptr_t>(s_It->second.GetEntity());
                        s_Col.m_UnlockedIface = s_BoolIface;
                        s_Col.m_HasUnlockedProbe = true;
                        s_Col.m_IsUnlocked = s_Unlocked;
                    }
                }
            }
        }
        if (!s_Col.m_HasSpatial && s_Col.m_UnlockedProbePtr != 0) {
            if (auto s_It = s_PromptSpatialByUnlockProbe.find(s_Col.m_UnlockedProbePtr); s_It != s_PromptSpatialByUnlockProbe.end()) {
                s_Col.m_SpatialEntityRef = s_It->second.m_SpatialRef;
                s_Col.m_WorldPos = s_It->second.m_WorldPos;
                s_Col.m_HasSpatial = true;
                s_Col.m_SpatialPriority = 4;
                s_Col.m_SpatialSource = "prompt-canstart";
            }
        }
    }

    const double s_ScanMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s_ScanStart).count();
    if (m_TrackedCollectibles.size() != m_LastLoggedCollectibleCount || s_HitVisitCap) {
        m_LastLoggedCollectibleCount = m_TrackedCollectibles.size();
        Logger::Info(
            "[StealthHUD] Collectible scan ({:.1f}ms): {} tracked, {} doors ({} catalog, {} nodes{}, {} non-spatial).",
            s_ScanMs, m_TrackedCollectibles.size(), m_TrackedDoors.size(), s_CatalogByDef.size(), s_Steps,
            s_HitVisitCap ? " CAP" : "", s_SkippedNonSpatial
        );
        for (size_t idx = 0; idx < m_TrackedCollectibles.size(); ++idx) {
            const auto& s_C = m_TrackedCollectibles[idx];
            const bool s_ColDone = (s_C.m_HasUnlockedProbe && s_C.m_IsUnlocked) || (s_C.m_HasInteractedProbe && s_C.m_HasInteracted);
            Logger::Info(
                "[StealthHUD]   #{} [{}] '{}' spatial={} via={} pos=({:.1f},{:.1f},{:.1f}) collected={} active={}",
                idx + 1, CategoryTag(s_C.m_Category),
                !s_C.m_DisplayTitle.empty() ? s_C.m_DisplayTitle : s_C.m_Name,
                s_C.m_HasSpatial ? "yes" : "NO",
                s_C.m_SpatialSource,
                s_C.m_WorldPos.x, s_C.m_WorldPos.y, s_C.m_WorldPos.z,
                s_ColDone ? "yes" : "no",
                s_C.m_IsActive ? "yes" : "no"
            );
        }
    }
}

void StealthHUD::PollDynamicCollectibles() {
    auto* s_EntMgr = SDK()->Globals()->EntityManager;
    auto* s_TypeReg = (SDK()->Globals()->TypeRegistry && *SDK()->Globals()->TypeRegistry) ? *SDK()->Globals()->TypeRegistry : nullptr;
    if (!s_EntMgr || !s_TypeReg) {
        return;
    }

    const STypeID* s_TypeColUI = s_TypeReg->GetTypeID("ZInteractionUIProvider_Collectible");
    const STypeID* s_TypeUnlockCol = s_TypeReg->GetTypeID("ZCLUnlockCollectible");
    const STypeID* s_TypeIsUnlocked = s_TypeReg->GetTypeID("ZCLIsCollectibleUnlocked");
    const STypeID* s_TypeColNotif = s_TypeReg->GetTypeID("ZUITriggerCollectibleNotificationEntity");
    const STypeID* s_TypeUnlockableUI = m_RadarIncludeUnlockables ? s_TypeReg->GetTypeID("ZInteractionUIProvider_Unlockable") : nullptr;

    struct DynItem {
        IEntityBlueprintFactory* m_Factory = nullptr;
        ZEntityRef m_Root;
    };
    std::queue<DynItem> s_Queue;
    std::unordered_set<BfsVisitKey, BfsVisitKeyHash> s_Visited;
    std::vector<ZEntityRef> s_LeafRoots;

    for (const auto& s_Dyn : s_EntMgr->m_DynamicEntities) {
        ZEntityRef s_Root = s_Dyn.second.first;
        auto* s_Factory = s_Dyn.second.second.GetResource();
        if (!s_Root || !s_Root.m_pObj || !s_Root.GetEntity() || !s_Factory) {
            continue;
        }
        if (IEntityBlueprintFactory* s_Bp = s_Factory->GetBlueprint()) {
            if (s_Bp->GetSubEntitiesCount() > 0) {
                const BfsVisitKey s_Key{reinterpret_cast<uintptr_t>(s_Bp), reinterpret_cast<uintptr_t>(s_Root.GetEntity())};
                if (s_Visited.insert(s_Key).second) {
                    s_Queue.push({s_Bp, s_Root});
                }
            }
            else {
                s_LeafRoots.push_back(s_Root);
            }
        }
    }

    auto s_TryTrackDyn = [&](const ZEntityRef& p_Sub, IEntityBlueprintFactory* p_ParentFactory, const ZEntityRef& p_ParentRoot) {
        if (!p_Sub || !p_Sub.m_pObj || !p_Sub.GetEntity() || reinterpret_cast<int64_t>(*p_Sub.m_pObj) < 0) {
            return;
        }
        const auto* s_Type = p_Sub->GetType();
        if (!s_Type) {
            return;
        }
        const bool s_HitColUI = HasInterfaceTypeFast(s_Type, s_TypeColUI);
        const bool s_HitUnlock = HasInterfaceTypeFast(s_Type, s_TypeUnlockCol);
        const bool s_HitIsUnlocked = HasInterfaceTypeFast(s_Type, s_TypeIsUnlocked);
        const bool s_HitNotif = HasInterfaceTypeFast(s_Type, s_TypeColNotif);
        const bool s_HitUnlockableUI = s_TypeUnlockableUI && HasInterfaceTypeFast(s_Type, s_TypeUnlockableUI);
        if (!s_HitColUI && !s_HitUnlock && !s_HitIsUnlocked && !s_HitNotif && !s_HitUnlockableUI) {
            return;
        }

        const uintptr_t s_EntPtr = reinterpret_cast<uintptr_t>(p_Sub.GetEntity());
        const uint64_t s_EntityId = s_Type->m_nEntityID;
        for (const auto& s_Ex : m_TrackedCollectibles) {
            if (s_Ex.m_EntityPtr == s_EntPtr || (s_EntityId != 0 && s_Ex.m_EntityId == s_EntityId)) {
                return;
            }
        }

        SVector3 s_WorldPos{};
        ZEntityRef s_SpatialRef = FindBestSpatialEntity(p_Sub, s_WorldPos);
        if (!s_SpatialRef && p_ParentRoot) {
            s_SpatialRef = FindBestSpatialEntity(p_ParentRoot, s_WorldPos);
        }
        if (!s_SpatialRef && p_ParentFactory && p_ParentRoot) {
            s_SpatialRef = FindChildSpatialEntity(p_ParentFactory, p_ParentRoot, s_WorldPos, nullptr, 96);
        }
        if (!s_SpatialRef) {
            return;
        }

        ZEntityRef s_DefRef{};
        int32_t s_ResIdx = -1;
        const size_t s_DefOff = s_HitUnlock ? 0x18 : (s_HitIsUnlocked ? 0x20 : (s_HitNotif ? 0xF0 : 0));
        if (s_DefOff != 0 && SafeReadResourceIndexAt(p_Sub.GetEntity(), s_DefOff, &s_ResIdx) && s_ResIdx >= 0) {
            SafeReadZEntityRefFromResource(s_ResIdx, &s_DefRef);
        }

        TInterfaceRef<IBoolValue> s_InteractedRef{};
        bool s_HasInteractedProbe = false;
        bool s_HasInteracted = false;
        if (s_HitColUI && SafeReadBoolInterfaceRefAt(p_Sub.GetEntity(), 0x118, &s_InteractedRef) && SafeIsInterfaceRefValid(s_InteractedRef)) {
            if (SafeReadBool(s_InteractedRef.m_pInterfaceRef, &s_HasInteracted)) {
                s_HasInteractedProbe = true;
            }
            ZEntityRef s_IntEnt{};
            if (!s_DefRef && SafeInterfaceRefToEntityRef(s_InteractedRef, &s_IntEnt) && s_IntEnt.GetEntity()
                && HasInterfaceTypeFast(s_IntEnt->GetType(), s_TypeIsUnlocked)) {
                if (SafeReadResourceIndexAt(s_IntEnt.GetEntity(), 0x20, &s_ResIdx) && s_ResIdx >= 0) {
                    SafeReadZEntityRefFromResource(s_ResIdx, &s_DefRef);
                }
            }
        }

        const uintptr_t s_DefKey = (s_DefRef && s_DefRef.GetEntity()) ? reinterpret_cast<uintptr_t>(s_DefRef.GetEntity()) : 0;

        for (auto& s_Ex : m_TrackedCollectibles) {
            if (s_DefKey != 0 && s_Ex.m_DefinitionKey != 0 && s_DefKey != s_Ex.m_DefinitionKey) {
                continue;
            }
            const bool s_SameDef = s_DefKey != 0 && s_DefKey == s_Ex.m_DefinitionKey;
            const bool s_Close = s_Ex.m_HasSpatial && Distance3D(s_Ex.m_WorldPos, s_WorldPos) < 1.5f;
            if (s_SameDef || s_Close) {
                if (!s_Ex.m_HasSpatial) {
                    s_Ex.m_SpatialEntityRef = s_SpatialRef;
                    s_Ex.m_WorldPos = s_WorldPos;
                    s_Ex.m_HasSpatial = true;
                    s_Ex.m_SpatialPriority = 3;
                    s_Ex.m_SpatialSource = "dynamic-upgrade";
                    m_PathUpdateAccumSec = 10.0;
                    Logger::Info("[StealthHUD] Dynamic spatial acquired for [{}] '{}'.", CategoryTag(s_Ex.m_Category), s_Ex.m_DisplayTitle);
                }
                return;
            }
        }

        TrackedCollectible s_Col;
        s_Col.m_EntityId = s_EntityId;
        s_Col.m_EntityPtr = s_EntPtr;
        s_Col.m_Entity = p_Sub;
        s_Col.m_SpatialEntityRef = s_SpatialRef;
        s_Col.m_WorldPos = s_WorldPos;
        s_Col.m_HasSpatial = true;
        s_Col.m_SpatialPriority = 3;
        s_Col.m_SpatialSource = "dynamic";
        s_Col.m_ParentName = "DynamicEntity";
        s_Col.m_Name = "(dynamic)";
        s_Col.m_Interfaces = DescribeEntityInterfaces(p_Sub);
        s_Col.m_DefinitionKey = s_DefKey;
        if (s_HasInteractedProbe) {
            s_Col.m_InteractedRef = s_InteractedRef;
            s_Col.m_HasInteractedProbe = true;
            s_Col.m_HasInteracted = s_HasInteracted;
        }
        if (s_DefRef && s_DefRef.GetEntity()) {
            const char* s_RawPtr = nullptr;
            uint32_t s_RawLen = 0;
            if (SafeReadZStringViewAt(s_DefRef.GetEntity(), 0x38, &s_RawPtr, &s_RawLen)) {
                s_Col.m_DisplayTitle = SanitizeAsciiDisplay(std::string_view(s_RawPtr, s_RawLen));
            }
        }
        s_Col.m_Category = ClassifyCollectible(s_Col.m_DisplayTitle, s_Col.m_ParentName, s_Col.m_Interfaces, "");
        s_Col.m_EntityFlags = p_Sub->m_nEntityFlags;
        const bool s_Activated = (s_Col.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_ACTIVATED)) != 0;
        const bool s_PreDeleted = (s_Col.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_PREDELETED)) != 0;
        s_Col.m_IsActive = s_Activated && !s_PreDeleted;

        Logger::Info("[StealthHUD] Dynamic collectible discovered: [{}] '{}'.", CategoryTag(s_Col.m_Category), s_Col.m_DisplayTitle);
        m_TrackedCollectibles.push_back(std::move(s_Col));
        m_PathUpdateAccumSec = 10.0;
    };

    for (const auto& s_Leaf : s_LeafRoots) {
        s_TryTrackDyn(s_Leaf, nullptr, {});
    }

    constexpr size_t k_MaxDynSteps = 24000;
    size_t s_Steps = 0;

    while (!s_Queue.empty() && s_Steps < k_MaxDynSteps) {
        DynItem s_Item = s_Queue.front();
        s_Queue.pop();
        if (!s_Item.m_Root || !s_Item.m_Factory) {
            continue;
        }

        const uint64_t s_SubCount = s_Item.m_Factory->GetSubEntitiesCount();
        for (uint64_t i = 0; i < s_SubCount && s_Steps < k_MaxDynSteps; ++i) {
            ++s_Steps;
            ZEntityRef s_Sub = s_Item.m_Factory->GetSubEntity(s_Item.m_Root.m_pObj, static_cast<int>(i));
            if (!s_Sub || !s_Sub.m_pObj || !s_Sub.GetEntity() || reinterpret_cast<int64_t>(*s_Sub.m_pObj) < 0) {
                continue;
            }
            if (auto* s_SubBp = s_Item.m_Factory->GetSubEntityBlueprint(static_cast<int>(i)); s_SubBp && s_SubBp->GetSubEntitiesCount() > 0) {
                const BfsVisitKey s_Key{reinterpret_cast<uintptr_t>(s_SubBp), reinterpret_cast<uintptr_t>(s_Sub.GetEntity())};
                if (s_Visited.insert(s_Key).second) {
                    s_Queue.push({s_SubBp, s_Sub});
                }
            }
            s_TryTrackDyn(s_Sub, s_Item.m_Factory, s_Item.m_Root);
        }
    }
}

void StealthHUD::SnapshotLockedDoors(std::vector<NavBlockedOBB>& p_Out) const {
    p_Out.clear();
    if (m_TrackedDoors.empty()) {
        return;
    }

    p_Out.reserve(m_TrackedDoors.size() / 2 + 8);
    for (const auto& s_Door : m_TrackedDoors) {
        if (!s_Door.m_DoorEntity || !s_Door.m_DoorEntity.IsValid() || !s_Door.m_SpatialRef || !s_Door.m_SpatialRef.IsValid()) {
            continue;
        }

        uint8_t s_State = 0;
        uint8_t s_OpenDisabled = 0;
        SVector3 s_GlobalSize(1.2f, 0.35f, 2.2f);
        if (!SafeReadDoorLockInfo(s_Door.m_DoorEntity.GetEntity(), &s_State, &s_OpenDisabled, &s_GlobalSize)) {
            continue;
        }

        // Verified in 007FirstLight.exe v1.4.1.0:
        //   Locked = (1, 2, 3, 0x10), Disabled = (0x0F), OpenDisabled = (m_isOpenDisabled != 0)
        //   Unlocked closed = 0, Open/broken = 4..9
        const bool s_IsBlocked = (s_State == 1 || s_State == 2 || s_State == 3 || s_State == 0x0F || s_State == 0x10 || s_OpenDisabled != 0);
        if (!s_IsBlocked) {
            continue;
        }

        auto* s_Spatial = s_Door.m_SpatialRef.QueryInterface<ZSpatialEntity>();
        SMatrix s_Mat{};
        if (!s_Spatial || !SafeReadSpatialMatrix(s_Spatial, &s_Mat)) {
            continue;
        }

        SVector3 s_Origin(s_Mat.Trans.x, s_Mat.Trans.y, s_Mat.Trans.z);
        if (!IsReasonableWorldPos(s_Origin)) {
            continue;
        }

        SVector3 s_AX(s_Mat.XAxis.x, s_Mat.XAxis.y, s_Mat.XAxis.z);
        SVector3 s_AY(s_Mat.YAxis.x, s_Mat.YAxis.y, s_Mat.YAxis.z);
        SVector3 s_AZ(s_Mat.ZAxis.x, s_Mat.ZAxis.y, s_Mat.ZAxis.z);
        s_AX.Normalize();
        s_AY.Normalize();
        s_AZ.Normalize();

        const float s_RawX = std::isfinite(s_GlobalSize.x) ? std::fabs(s_GlobalSize.x) : 1.2f;
        const float s_RawY = std::isfinite(s_GlobalSize.y) ? std::fabs(s_GlobalSize.y) : 0.4f;
        const float s_RawZ = std::isfinite(s_GlobalSize.z) ? std::fabs(s_GlobalSize.z) : 2.2f;

        // Pad thickness to >= 0.58m so thin door slabs reliably intersect crossing NavMesh portals,
        // and span vertical height covering both floor portal and door frame.
        const SVector3 s_Half(
            std::clamp(s_RawX * 0.55f, 0.58f, 2.2f),
            std::clamp(s_RawY * 0.55f, 0.58f, 2.2f),
            std::clamp(s_RawZ * 0.65f, 1.15f, 2.6f)
        );
        const SVector3 s_Center = s_Origin + s_AZ * (s_Half.z * 0.35f);

        const float s_Ex = std::fabs(s_AX.x) * s_Half.x + std::fabs(s_AY.x) * s_Half.y + std::fabs(s_AZ.x) * s_Half.z;
        const float s_Ey = std::fabs(s_AX.y) * s_Half.x + std::fabs(s_AY.y) * s_Half.y + std::fabs(s_AZ.y) * s_Half.z;
        const float s_Ez = std::fabs(s_AX.z) * s_Half.x + std::fabs(s_AY.z) * s_Half.y + std::fabs(s_AZ.z) * s_Half.z;

        NavBlockedOBB s_Obb{};
        s_Obb.m_Center = s_Center;
        s_Obb.m_AxisX = s_AX;
        s_Obb.m_AxisY = s_AY;
        s_Obb.m_AxisZ = s_AZ;
        s_Obb.m_HalfSize = s_Half;
        s_Obb.m_AabbMin = SVector3(s_Center.x - s_Ex, s_Center.y - s_Ey, s_Center.z - s_Ez);
        s_Obb.m_AabbMax = SVector3(s_Center.x + s_Ex, s_Center.y + s_Ey, s_Center.z + s_Ez);
        s_Obb.m_PenaltyMeters = 160.0f;
        s_Obb.m_IsLockedDoor = true;
        p_Out.push_back(s_Obb);
    }
}

bool StealthHUD::IsCollectibleRemaining(const CollectibleMarkerSnapshot& p_Item) {
    const bool s_Collected = (p_Item.m_HasUnlockedProbe && p_Item.m_IsUnlocked)
                             || (p_Item.m_HasInteractedProbe && p_Item.m_HasInteracted);
    if (s_Collected) {
        return false;
    }
    const bool s_PreDeleted = (p_Item.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_PREDELETED)) != 0;
    if (s_PreDeleted) {
        return false;
    }
    // Verified collectibles (unlock/interacted probe or catalog ZCollectibleDefinition) stay visible
    // even while deactivated inside a closed safe or container.
    if (p_Item.m_HasUnlockedProbe || p_Item.m_HasInteractedProbe || p_Item.m_HasDefinition) {
        return true;
    }
    return p_Item.m_IsActive;
}

void StealthHUD::UpdateCollectiblePositions() {
    for (auto& s_C : m_TrackedCollectibles) {
        const bool s_WasCollected = (s_C.m_HasUnlockedProbe && s_C.m_IsUnlocked) || (s_C.m_HasInteractedProbe && s_C.m_HasInteracted);

        if (s_C.m_HasUnlockedProbe && s_C.m_UnlockedProbeEntity && s_C.m_UnlockedProbeEntity.IsValid() && s_C.m_UnlockedIface) {
            bool s_Unlocked = false;
            if (SafeReadBool(s_C.m_UnlockedIface, &s_Unlocked)) {
                s_C.m_IsUnlocked = s_Unlocked;
            }
        }

        if (s_C.m_HasInteractedProbe && SafeIsInterfaceRefValid(s_C.m_InteractedRef)) {
            bool s_Interacted = false;
            if (SafeReadBool(s_C.m_InteractedRef.m_pInterfaceRef, &s_Interacted)) {
                s_C.m_HasInteracted = s_Interacted;
            }
        }

        const bool s_NowCollected = (s_C.m_HasUnlockedProbe && s_C.m_IsUnlocked) || (s_C.m_HasInteractedProbe && s_C.m_HasInteracted);
        if (!s_WasCollected && s_NowCollected) {
            Logger::Info("[StealthHUD] Collectible collected: [{}] '{}'.", CategoryTag(s_C.m_Category), s_C.m_DisplayTitle);
        }

        if (s_C.m_Entity && s_C.m_Entity.IsValid()) {
            s_C.m_EntityFlags = s_C.m_Entity->m_nEntityFlags;
            const bool s_Activated = (s_C.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_ACTIVATED)) != 0;
            const bool s_PreDeleted = (s_C.m_EntityFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_PREDELETED)) != 0;
            s_C.m_IsActive = s_Activated && !s_PreDeleted;
        }
        else {
            s_C.m_IsActive = false;
        }

        if (s_C.m_SpatialEntityRef && s_C.m_SpatialEntityRef.IsValid()) {
            const int16_t s_SpFlags = s_C.m_SpatialEntityRef->m_nEntityFlags;
            const bool s_SpPreDeleted = (s_SpFlags & static_cast<int16_t>(ZEntityImpl::EEntityFlags::ENTITYFLAG_PREDELETED)) != 0;
            if (s_SpPreDeleted) {
                s_C.m_IsActive = false;
            }
            auto* s_Spatial = s_C.m_SpatialEntityRef.QueryInterface<ZSpatialEntity>();
            SVector3 s_Pos{};
            if (s_Spatial && SafeReadSpatialPos(s_Spatial, &s_Pos) && IsReasonableWorldPos(s_Pos)) {
                s_C.m_WorldPos = s_Pos;
                s_C.m_HasSpatial = true;
            }
        }
        else if (!s_C.m_Entity || !s_C.m_Entity.IsValid()) {
            s_C.m_HasSpatial = false;
        }
    }
}

void StealthHUD::PollProbesAndEvaluate(double /*p_DeltaSec*/) {
    bool s_Alerted = false;
    bool s_InCombat = false;
    int32_t s_NpcsInCombat = 0;
    bool s_TrespasserSpotted = false;
    bool s_EspionageCombat = false;
    bool s_EspionageManhunt = false;
    int32_t s_EspionageCombatants = 0;
    bool s_InEspionageArea = false;
    bool s_Trespassing = false;
    bool s_SoftTrespassing = false;
    bool s_Bluffing = false;
    bool s_ActiveBluffing = false;
    bool s_ConfrontationBluffing = false;
    bool s_AnyNpcBluffed = false;
    bool s_BluffedNpcSeesPlayer = false;
    float s_ConfrontationPct = 0.0f;

    bool s_AnyActive = false;
    std::vector<ProbeSnapshot> s_ProbeSnaps;
    s_ProbeSnaps.reserve(m_Probes.size());

    for (auto& s_Probe : m_Probes) {
        ProbeSnapshot s_Snap;
        s_Snap.m_Label = s_Probe.m_Label;
        s_Snap.m_PropertySummary = s_Probe.m_PropertySummary;

        if (!s_Probe.m_Disabled && s_Probe.m_Entity) {
            bool s_Ok = false;
            switch (s_Probe.m_ValueType) {
            case EProbeValueType::Bool: {
                bool s_Val = false;
                s_Ok = SafeReadBool(s_Probe.m_BoolIface, &s_Val);
                if (s_Ok) {
                    s_Probe.m_BoolValue = s_Val;
                    s_Snap.m_ValueText = s_Val ? "true" : "false";
                }
                break;
            }
            case EProbeValueType::Int: {
                int32_t s_Val = 0;
                s_Ok = SafeReadInt(s_Probe.m_IntIface, &s_Val);
                if (s_Ok) {
                    s_Probe.m_IntValue = s_Val;
                    s_Snap.m_ValueText = std::to_string(s_Val);
                }
                break;
            }
            case EProbeValueType::Float: {
                float s_Val = 0.0f;
                s_Ok = SafeReadFloat(s_Probe.m_FloatIface, &s_Val);
                if (s_Ok) {
                    s_Probe.m_FloatValue = s_Val;
                    char s_Buf[32];
                    std::snprintf(s_Buf, sizeof(s_Buf), "%.2f", s_Val);
                    s_Snap.m_ValueText = s_Buf;
                }
                break;
            }
            }

            if (!s_Ok) {
                s_Probe.m_Disabled = true;
                s_Probe.m_StatusText = "Read exception";
                Logger::Warn("[StealthHUD] Probe '{}' threw exception on read; disabled safely.", s_Probe.m_Label);
            }
            else {
                s_AnyActive = true;
                s_Snap.m_Active = true;

                switch (s_Probe.m_Role) {
                case EProbeRole::Alerted: s_Alerted = s_Probe.m_BoolValue; break;
                case EProbeRole::InCombat: s_InCombat = s_Probe.m_BoolValue; break;
                case EProbeRole::NpcsInCombat: s_NpcsInCombat = s_Probe.m_IntValue; break;
                case EProbeRole::TrespasserSpotted: s_TrespasserSpotted = s_Probe.m_BoolValue; break;
                case EProbeRole::EspionageCombat: s_EspionageCombat = s_Probe.m_BoolValue; break;
                case EProbeRole::EspionageManhunt: s_EspionageManhunt = s_Probe.m_BoolValue; break;
                case EProbeRole::EspionageCombatants: s_EspionageCombatants = s_Probe.m_IntValue; break;
                case EProbeRole::InEspionageArea: s_InEspionageArea = s_Probe.m_BoolValue; break;
                case EProbeRole::Trespassing: s_Trespassing = s_Probe.m_BoolValue; break;
                case EProbeRole::SoftTrespassing: s_SoftTrespassing = s_Probe.m_BoolValue; break;
                case EProbeRole::Bluffing: s_Bluffing = s_Probe.m_BoolValue; break;
                case EProbeRole::ActiveBluffing: s_ActiveBluffing = s_Probe.m_BoolValue; break;
                case EProbeRole::ConfrontationBluffing: s_ConfrontationBluffing = s_Probe.m_BoolValue; break;
                case EProbeRole::AnyNpcBluffed: s_AnyNpcBluffed = s_Probe.m_BoolValue; break;
                case EProbeRole::BluffedNpcSeesPlayer: s_BluffedNpcSeesPlayer = s_Probe.m_BoolValue; break;
                case EProbeRole::ConfrontationEscalation: s_ConfrontationPct = s_Probe.m_FloatValue; break;
                case EProbeRole::LetterboxActive: break;
                }
            }
        }
        else {
            s_Snap.m_ValueText = "-";
        }

        s_Snap.m_StatusText = s_Probe.m_StatusText;
        s_ProbeSnaps.push_back(std::move(s_Snap));
    }

    if (m_InPlayableMission && !m_CompromisedLatched) {
        std::string s_Trigger;
        if (s_EspionageManhunt) {
            s_Trigger = "Manhunt Triggered";
        }
        else if (s_InCombat || s_EspionageCombat || s_NpcsInCombat > 0 || s_EspionageCombatants > 0) {
            s_Trigger = "Entered Combat";
        }
        else if (s_TrespasserSpotted) {
            s_Trigger = "Spotted Trespassing";
        }
        else if (s_Alerted) {
            s_Trigger = "Alert Triggered";
        }

        if (!s_Trigger.empty()) {
            m_CompromisedLatched = true;
            m_CompromiseReason = s_Trigger;
            m_CompromiseTimeSec = m_RunElapsedSec;
            Logger::Info("[StealthHUD] Run compromised: {} at {}.", m_CompromiseReason, FormatDuration(m_CompromiseTimeSec));
        }
    }

    const bool s_AnyBluff = s_Bluffing || s_ActiveBluffing || s_ConfrontationBluffing;
    const bool s_AnyTrespass = s_Trespassing || s_SoftTrespassing;
    const bool s_HasCaution = s_AnyBluff || s_AnyTrespass || s_AnyNpcBluffed || s_BluffedNpcSeesPlayer || s_ConfrontationPct > 0.01f;

    EStealthGrade s_Grade = EStealthGrade::Clean;
    std::string s_LiveLabel = "UNSEEN";

    if (m_CompromisedLatched) {
        s_Grade = EStealthGrade::Compromised;
        if (s_EspionageManhunt) {
            s_LiveLabel = "MANHUNT";
        }
        else if (s_InCombat || s_EspionageCombat || s_NpcsInCombat > 0) {
            s_LiveLabel = "IN COMBAT";
        }
        else {
            s_LiveLabel = "COMPROMISED";
        }
    }
    else if (s_HasCaution) {
        s_Grade = EStealthGrade::Caution;
        if (s_ConfrontationBluffing || s_ConfrontationPct > 0.01f) {
            s_LiveLabel = "CONFRONTATION";
        }
        else if (s_AnyBluff) {
            s_LiveLabel = "BLUFFING";
        }
        else if (s_Trespassing) {
            s_LiveLabel = "TRESPASSING";
        }
        else if (s_SoftTrespassing) {
            s_LiveLabel = "RESTRICTED";
        }
        else {
            s_LiveLabel = "CAUTION";
        }
    }

    SVector3 s_ViewerPos{};
    const bool s_HasViewer = TryGetViewerPosition(s_ViewerPos);

    std::vector<CollectibleMarkerSnapshot> s_ColSnaps;
    s_ColSnaps.reserve(m_TrackedCollectibles.size());
    int32_t s_ActiveInScene = 0;
    int32_t s_InRange = 0;

    for (const auto& s_C : m_TrackedCollectibles) {
        CollectibleMarkerSnapshot s_M;
        s_M.m_EntityId = (s_C.m_EntityPtr != 0) ? static_cast<uint64_t>(s_C.m_EntityPtr) : s_C.m_EntityId;
        s_M.m_Name = s_C.m_Name;
        s_M.m_DisplayTitle = s_C.m_DisplayTitle;
        s_M.m_ParentName = s_C.m_ParentName;
        s_M.m_Interfaces = s_C.m_Interfaces;
        s_M.m_Properties = s_C.m_Properties;
        s_M.m_Category = s_C.m_Category;
        s_M.m_WorldPos = s_C.m_WorldPos;
        s_M.m_HasSpatial = s_C.m_HasSpatial;
        s_M.m_HasDefinition = (s_C.m_DefinitionKey != 0);
        s_M.m_HasUnlockedProbe = s_C.m_HasUnlockedProbe;
        s_M.m_IsUnlocked = s_C.m_IsUnlocked;
        s_M.m_HasInteractedProbe = s_C.m_HasInteractedProbe;
        s_M.m_HasInteracted = s_C.m_HasInteracted;
        s_M.m_IsActive = s_C.m_IsActive;
        s_M.m_EntityFlags = s_C.m_EntityFlags;
        s_M.m_Distance = (s_HasViewer && s_C.m_HasSpatial) ? Distance3D(s_ViewerPos, s_C.m_WorldPos) : -1.0f;

        const bool s_IsRemaining = IsCollectibleRemaining(s_M);
        if (s_M.m_HasSpatial && (!m_RadarHideInactive || s_IsRemaining) && IsCategoryEnabled(s_M.m_Category)) {
            ++s_ActiveInScene;
            if (s_M.m_Distance >= 0.0f && s_M.m_Distance <= m_RadarMaxDistance) {
                ++s_InRange;
            }
        }

        s_ColSnaps.push_back(std::move(s_M));
    }

    std::sort(s_ColSnaps.begin(), s_ColSnaps.end(), [](const CollectibleMarkerSnapshot& a, const CollectibleMarkerSnapshot& b) {
        if (a.m_Distance < 0.0f) return false;
        if (b.m_Distance < 0.0f) return true;
        return a.m_Distance < b.m_Distance;
    });

    if (m_PathUpdateAccumSec >= 0.24) {
        m_PathUpdateAccumSec = 0.0;
        UpdateGuidePath(s_ColSnaps);
    }

    StealthSnapshot s_NewSnap;
    s_NewSnap.m_Grade = s_Grade;
    s_NewSnap.m_LiveSubState = std::move(s_LiveLabel);
    s_NewSnap.m_CompromiseReason = m_CompromiseReason;
    s_NewSnap.m_CompromiseTimeSec = m_CompromiseTimeSec;
    s_NewSnap.m_RunElapsedSec = m_RunElapsedSec;
    s_NewSnap.m_NpcsInCombat = s_NpcsInCombat;
    s_NewSnap.m_EspionageCombatants = s_EspionageCombatants;
    s_NewSnap.m_ConfrontationPct = s_ConfrontationPct;
    s_NewSnap.m_InEspionageArea = s_InEspionageArea;
    s_NewSnap.m_Trespassing = s_AnyTrespass;
    s_NewSnap.m_Bluffing = s_AnyBluff;
    s_NewSnap.m_AnyProbeActive = s_AnyActive;
    s_NewSnap.m_InPlayableMission = m_InPlayableMission;
    s_NewSnap.m_IsTacSim = m_IsTacSim;
    s_NewSnap.m_IsHub = m_IsHub;
    s_NewSnap.m_ModeTag = m_ModeTag;
    s_NewSnap.m_MissionTitle = m_MissionTitle;
    s_NewSnap.m_CheckpointTitle = m_CheckpointTitle;
    s_NewSnap.m_Probes = std::move(s_ProbeSnaps);
    s_NewSnap.m_Collectibles = std::move(s_ColSnaps);
    s_NewSnap.m_ActiveCollectiblesInScene = s_ActiveInScene;
    s_NewSnap.m_CollectiblesInRange = s_InRange;
    s_NewSnap.m_GuidePath = m_LiveGuidePath;

    std::lock_guard s_Lock(m_StateMutex);
    m_Snapshot = std::move(s_NewSnap);
}

void StealthHUD::UpdateGuidePath(const std::vector<CollectibleMarkerSnapshot>& p_ColSnaps) {
    GuidePathSnapshot s_Snap{};
    s_Snap.m_NavStats = m_NavPathfinder.GetStats();

    if (!m_GuidePathEnabled || (!m_InPlayableMission && !m_IsHub) || !m_NavPathfinder.HasGraph()) {
        m_LiveGuidePath = std::move(s_Snap);
        return;
    }

    SVector3 s_PlayerFeet{};
    if (!TryGetPlayerFeetPosition(s_PlayerFeet)) {
        m_LiveGuidePath = std::move(s_Snap);
        return;
    }

    uint64_t s_PinnedId = m_PinnedCollectibleId.load(std::memory_order_acquire);
    std::vector<const CollectibleMarkerSnapshot*> s_Eligible;
    s_Eligible.reserve(p_ColSnaps.size());

    for (const auto& s_C : p_ColSnaps) {
        if (!s_C.m_HasSpatial || !IsCategoryEnabled(s_C.m_Category)) {
            continue;
        }
        const bool s_IsRemaining = IsCollectibleRemaining(s_C);
        if (m_RadarHideInactive && !s_IsRemaining) {
            continue;
        }
        if (s_C.m_Distance >= 0.0f && s_C.m_Distance > m_RadarMaxDistance && s_C.m_EntityId != s_PinnedId) {
            continue;
        }
        s_Eligible.push_back(&s_C);
    }

    const bool s_DoCycle = m_RequestCycleGuideTarget.exchange(false, std::memory_order_acq_rel);
    if (s_DoCycle && !s_Eligible.empty()) {
        const uint64_t s_CurId = (s_PinnedId != 0) ? s_PinnedId : m_LiveGuidePath.m_TargetEntityId;
        size_t s_CurIdx = 0;
        bool s_FoundCur = false;
        for (size_t i = 0; i < s_Eligible.size(); ++i) {
            if (s_Eligible[i]->m_EntityId == s_CurId) {
                s_CurIdx = i;
                s_FoundCur = true;
                break;
            }
        }

        const size_t s_NextIdx = s_FoundCur ? ((s_CurIdx + 1) % s_Eligible.size()) : 0;
        if (s_NextIdx == 0) {
            s_PinnedId = 0;
        }
        else {
            s_PinnedId = s_Eligible[s_NextIdx]->m_EntityId;
        }
        m_PinnedCollectibleId.store(s_PinnedId, std::memory_order_release);
        Logger::Info(
            "[StealthHUD] GPS guide target -> [{}/{}] {} ({}).",
            s_NextIdx + 1, s_Eligible.size(), CategoryTag(s_Eligible[s_NextIdx]->m_Category),
            (s_PinnedId == 0) ? "auto-nearest" : "pinned"
        );
    }

    const CollectibleMarkerSnapshot* s_Target = nullptr;
    int32_t s_TargetIdx = 0;
    if (s_PinnedId != 0) {
        for (size_t i = 0; i < s_Eligible.size(); ++i) {
            if (s_Eligible[i]->m_EntityId == s_PinnedId) {
                s_Target = s_Eligible[i];
                s_TargetIdx = static_cast<int32_t>(i + 1);
                break;
            }
        }
    }

    if (!s_Target) {
        if (s_PinnedId != 0) {
            // Pinned collectible was picked up or unloaded -> auto-return to nearest.
            s_PinnedId = 0;
            m_PinnedCollectibleId.store(0, std::memory_order_release);
        }
        if (!s_Eligible.empty()) {
            s_Target = s_Eligible.front();
            s_TargetIdx = 1;
        }
    }

    if (!s_Target) {
        m_LiveGuidePath = std::move(s_Snap);
        return;
    }

    std::vector<NavBlockedOBB> s_LockedDoors;
    if (m_GuidePathAvoidObstacles) {
        SnapshotLockedDoors(s_LockedDoors);
    }
    s_Snap.m_NavStats.m_TrackedDoors = m_TrackedDoors.size();
    s_Snap.m_NavStats.m_LockedDoors = s_LockedDoors.size();

    NavPathResult s_Path = m_NavPathfinder.ComputePath(
        SDK()->Globals()->Pathfinder, s_PlayerFeet, s_Target->m_WorldPos, m_GuidePathAvoidObstacles, s_LockedDoors
    );
    if (!s_Path.m_Valid) {
        m_LiveGuidePath = std::move(s_Snap);
        return;
    }

    s_Snap.m_Valid = true;
    s_Snap.m_IsPartial = s_Path.m_IsPartial;
    s_Snap.m_CrossedLockedDoor = s_Path.m_CrossedLockedDoor;
    s_Snap.m_IsPinned = (s_PinnedId != 0);
    s_Snap.m_TargetIndex = s_TargetIdx;
    s_Snap.m_EligibleCount = static_cast<int32_t>(s_Eligible.size());
    s_Snap.m_TargetEntityId = s_Target->m_EntityId;
    s_Snap.m_TargetCategory = s_Target->m_Category;
    s_Snap.m_TargetLabel = !s_Target->m_DisplayTitle.empty() ? s_Target->m_DisplayTitle : CategoryTag(s_Target->m_Category);
    s_Snap.m_StraightDistance = Distance3D(s_PlayerFeet, s_Target->m_WorldPos);
    s_Snap.m_WalkDistance = s_Path.m_PathLengthMeters;
    s_Snap.m_RemainingGap = s_Path.m_RemainingGapMeters;
    s_Snap.m_PlayerPos = s_PlayerFeet;
    s_Snap.m_GoalPos = s_Target->m_WorldPos;
    s_Snap.m_Points = std::move(s_Path.m_Points);
    s_Snap.m_LockedTailPoints = std::move(s_Path.m_LockedTailPoints);

    m_LiveGuidePath = std::move(s_Snap);
}

void StealthHUD::PublishClearedSnapshot() {
    StealthSnapshot s_Cleared;
    s_Cleared.m_Grade = EStealthGrade::Clean;
    s_Cleared.m_LiveSubState = "UNSEEN";
    s_Cleared.m_InPlayableMission = m_InPlayableMission;
    s_Cleared.m_IsTacSim = m_IsTacSim;
    s_Cleared.m_IsHub = m_IsHub;
    s_Cleared.m_ModeTag = m_ModeTag;
    s_Cleared.m_MissionTitle = m_MissionTitle;
    s_Cleared.m_CheckpointTitle = m_CheckpointTitle;

    std::lock_guard s_Lock(m_StateMutex);
    m_Snapshot = std::move(s_Cleared);
}

void StealthHUD::ResetRunState(const char* p_Reason) {
    m_CompromisedLatched = false;
    m_CompromiseReason.clear();
    m_CompromiseTimeSec = 0.0;
    m_RunElapsedSec = 0.0;
    PublishClearedSnapshot();
    Logger::Info("[StealthHUD] Stealth status reset ({}).", p_Reason ? p_Reason : "unknown");
}

void StealthHUD::ScanLoadedSceneEntities() {
    auto* s_Sceneflow = SDK()->Globals()->GameSceneflowModule;
    auto* s_SceneCtx = s_Sceneflow ? s_Sceneflow->m_pEntitySceneContext : nullptr;
    if (!s_SceneCtx || !s_SceneCtx->m_SceneConfig) {
        Logger::Warn("[StealthHUD] Scene context not ready for scan.");
        return;
    }

    std::vector<SceneEntityMatch> s_Matches;
    std::unordered_set<uint64_t> s_Visited;
    std::queue<std::pair<IEntityBlueprintFactory*, ZEntityRef>> s_Queue;

    for (const auto& s_Brick : s_SceneCtx->m_SceneConfig->m_aMainBricks) {
        if (s_Brick.m_EntityType && s_Brick.m_BrickFactory) {
            s_Queue.emplace(s_Brick.m_BrickFactory->GetBlueprint(), ZEntityRef(s_Brick.m_EntityType));
        }
    }

    for (const auto& s_Brick : s_SceneCtx->m_aDynamicBrickEntities) {
        if (!s_Brick.second) continue;
        auto s_It = s_SceneCtx->m_aDynamicBrickBlueprintFactories.find(s_Brick.first);
        if (s_It != s_SceneCtx->m_aDynamicBrickBlueprintFactories.end() && s_It->second) {
            s_Queue.emplace(s_It->second, ZEntityRef(s_Brick.second));
        }
    }

    size_t s_Walked = 0;
    while (!s_Queue.empty() && s_Matches.size() < 200 && s_Walked < 150000) {
        auto [s_Bp, s_Root] = s_Queue.front();
        s_Queue.pop();
        if (!s_Bp || !s_Root) continue;

        const uint64_t s_Count = s_Bp->GetSubEntitiesCount();
        const bool s_IsTemplate = s_Bp->IsTemplateEntityBlueprintFactory();
        const auto* s_TemplateBp = s_IsTemplate ? reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_Bp)->m_pTemplateEntityBlueprint : nullptr;

        for (uint64_t i = 0; i < s_Count && s_Matches.size() < 200 && s_Walked < 150000; ++i) {
            ++s_Walked;
            ZEntityRef s_Ref = s_Bp->GetSubEntity(s_Root.m_pObj, static_cast<int>(i));
            if (!s_Ref || !s_Ref.m_pObj || !s_Ref.GetEntity() || reinterpret_cast<int64_t>(*s_Ref.m_pObj) < 0 || !s_Ref->GetType()) {
                continue;
            }

            if (auto* s_SubBp = s_Bp->GetSubEntityBlueprint(static_cast<int>(i)); s_SubBp && s_SubBp->GetSubEntitiesCount() > 0) {
                s_Queue.emplace(s_SubBp, s_Ref);
            }

            const uint64_t s_EntityId = s_Ref->GetType()->m_nEntityID;
            if (!s_Visited.insert(s_EntityId).second) {
                continue;
            }

            const std::string s_Ifaces = DescribeEntityInterfaces(s_Ref);
            if (!ContainsStealthKeywordCI(s_Ifaces) && !IsCollectibleInterface(s_Ifaces, true)) {
                continue;
            }

            std::string s_Name;
            if (s_TemplateBp && i < s_TemplateBp->subEntities.size()) {
                s_Name = SafeZStringToStd(s_TemplateBp->subEntities[i].entityName);
            }

            bool s_HasRef = false;
            SceneEntityMatch s_Match;
            s_Match.m_EntityId = s_EntityId;
            s_Match.m_Name = s_Name.empty() ? "(unnamed)" : s_Name;
            s_Match.m_Interfaces = s_Ifaces;
            s_Match.m_Properties = DescribeEntityProperties(s_Ref, s_HasRef);
            s_Matches.push_back(std::move(s_Match));
        }
    }

    Logger::Info("[StealthHUD] Scene scan found {} stealth/challenge/collectible entities:", s_Matches.size());
    for (const auto& s_M : s_Matches) {
        Logger::Info("  [0x{:016X}] {} | Ifaces: {} | Props: {}", s_M.m_EntityId, s_M.m_Name, s_M.m_Interfaces, s_M.m_Properties);
    }

    std::lock_guard s_Lock(m_DiagMutex);
    m_ScannedEntities = std::move(s_Matches);
}

void StealthHUD::OnDrawMenu(zknt::IImGuiRenderer* /*p_Renderer*/) {
    if (ImGui::Button(ICON_MD_VISIBILITY " STEALTH & RADAR")) {
        m_ShowSettingsWindow = !m_ShowSettingsWindow;
    }
}

bool StealthHUD::CanDrawGameplayLive() const {
    auto* s_Sceneflow = SDK()->Globals()->GameSceneflowModule;
    auto* s_SceneCtx = s_Sceneflow ? s_Sceneflow->m_pEntitySceneContext : nullptr;
    const bool s_ScenePlaying = s_SceneCtx && s_SceneCtx->m_LoadingStage == ESceneLoadingStage::eLoading_ScenePlaying;
    if (!s_ScenePlaying) {
        return false;
    }

    const bool s_GamePaused = SDK()->Globals()->GameTimeManager && SDK()->Globals()->GameTimeManager->m_bPaused;
    if (s_GamePaused) {
        return false;
    }

    if (auto* s_Prog = SDK()->Globals()->KntGameProgressionManager) {
        if (!s_Prog->m_rCurrentCheckpointEntity) {
            return false;
        }
        const std::string s_LiveCp = SafeZStringToStd(s_Prog->m_rCurrentCheckpointEntity.m_pInterfaceRef->m_name);
        if (s_LiveCp == "Boot" || s_LiveCp == "MainMenu") {
            return false;
        }
    }

    const bool s_InCutscene = m_HideInCutscenes && m_LiveLetterboxActive.load(std::memory_order_acquire);
    return !s_InCutscene;
}

void StealthHUD::OnDrawUI(zknt::IImGuiRenderer* p_Renderer, bool p_HasFocus) {
    StealthSnapshot s_Snap;
    {
        std::lock_guard s_Lock(m_StateMutex);
        s_Snap = m_Snapshot;
    }

    const bool s_CanDrawGameplay = CanDrawGameplayLive();

    const bool s_AllowedInCurrentMode =
        (s_Snap.m_InPlayableMission && !s_Snap.m_IsTacSim && m_ShowInCampaign)
        || (s_Snap.m_InPlayableMission && s_Snap.m_IsTacSim && m_ShowInTacSim)
        || (s_Snap.m_IsHub && m_ShowInHub);

    if (m_RadarEnabled && s_CanDrawGameplay && (s_Snap.m_InPlayableMission || (s_Snap.m_IsHub && m_ShowInHub))) {
        DrawCollectibleRadar(p_Renderer, s_Snap);
    }

    const bool s_ShowSettingsPreview = p_HasFocus && m_ShowSettingsWindow;
    if (m_HudEnabled && ((s_CanDrawGameplay && s_AllowedInCurrentMode) || s_ShowSettingsPreview)) {
        DrawStealthOverlay(p_Renderer, s_Snap);
    }

    if (p_HasFocus && m_ShowSettingsWindow) {
        DrawSettingsWindow(p_Renderer, s_Snap);
    }
}

void StealthHUD::OnDepthDraw3D(zknt::IDirectXTKRenderer* p_Renderer) {
    if (!p_Renderer || !m_GuidePathEnabled || !CanDrawGameplayLive()) {
        return;
    }

    GuidePathSnapshot s_Path;
    bool s_Allowed = false;
    {
        std::lock_guard s_Lock(m_StateMutex);
        s_Allowed = m_Snapshot.m_InPlayableMission || (m_Snapshot.m_IsHub && m_ShowInHub);
        s_Path = m_Snapshot.m_GuidePath;
    }

    if (!s_Allowed || !s_Path.m_Valid || s_Path.m_Points.size() < 2) {
        return;
    }

    const ImVec4 s_Cat = CategoryColor(s_Path.m_TargetCategory);
    const float s_BaseAlpha = m_GuidePathOpacity;
    const auto s_NowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();
    const float s_TimeSec = static_cast<float>(s_NowMs % 600000) * 0.001f;

    SVector3 s_CamPos{};
    const bool s_HasCam = TryGetViewerPosition(s_CamPos);

    auto s_Dot3 = [](const SVector3& a, const SVector3& b) noexcept -> float {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    };
    auto s_Cross3 = [](const SVector3& a, const SVector3& b) noexcept -> SVector3 {
        return {
            a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x
        };
    };
    auto s_Norm3 = [](const SVector3& v, SVector3& p_Out) noexcept -> bool {
        const float s_LenSq = v.x * v.x + v.y * v.y + v.z * v.z;
        if (s_LenSq < 1e-8f) {
            return false;
        }
        const float s_Inv = 1.0f / std::sqrt(s_LenSq);
        p_Out = {v.x * s_Inv, v.y * s_Inv, v.z * s_Inv};
        return true;
    };

    const size_t s_PtCount = s_Path.m_Points.size();
    std::vector<float> s_CumDist(s_PtCount, 0.0f);
    for (size_t i = 1; i < s_PtCount; ++i) {
        s_CumDist[i] = s_CumDist[i - 1] + Distance3D(s_Path.m_Points[i - 1], s_Path.m_Points[i]);
    }
    const float s_TotalDist = s_CumDist.back();

    // Compute per-vertex smooth tangent, camera-facing ribbon side vector (prevents edge-on flattening on upper floors),
    // distance-balanced width scale, and Bond/camera clearance fade.
    std::vector<SVector3> s_Side(s_PtCount, SVector3(1.0f, 0.0f, 0.0f));
    std::vector<SVector3> s_ToCam(s_PtCount, SVector3(0.0f, 0.0f, 1.0f));
    std::vector<float> s_Fade(s_PtCount, 0.0f);
    std::vector<float> s_WidthScale(s_PtCount, 1.0f);

    for (size_t i = 0; i < s_PtCount; ++i) {
        SVector3 s_Tan(1.0f, 0.0f, 0.0f);
        SVector3 s_DPrev{};
        SVector3 s_DNext{};
        const bool s_HasPrev = (i > 0) && s_Norm3(s_Path.m_Points[i] - s_Path.m_Points[i - 1], s_DPrev);
        const bool s_HasNext = (i + 1 < s_PtCount) && s_Norm3(s_Path.m_Points[i + 1] - s_Path.m_Points[i], s_DNext);
        if (s_HasPrev && s_HasNext) {
            if (!s_Norm3(s_DPrev + s_DNext, s_Tan)) {
                s_Tan = s_DNext;
            }
        }
        else if (s_HasNext) {
            s_Tan = s_DNext;
        }
        else if (s_HasPrev) {
            s_Tan = s_DPrev;
        }

        float s_CamDist = 8.0f;
        SVector3 s_ViewDir(0.0f, 0.0f, 1.0f);
        if (s_HasCam) {
            const SVector3 s_Diff = s_CamPos - s_Path.m_Points[i];
            s_CamDist = std::sqrt(s_Diff.x * s_Diff.x + s_Diff.y * s_Diff.y + s_Diff.z * s_Diff.z);
            if (s_CamDist > 1e-4f) {
                s_ViewDir = s_Diff * (1.0f / s_CamDist);
            }
        }
        s_ToCam[i] = s_ViewDir;

        // Camera-facing side vector stays lush on horizontal landings at eye level and flat on the floor near Bond.
        SVector3 s_B = s_Cross3(s_Tan, s_ViewDir);
        if (!s_Norm3(s_B, s_B)) {
            if (!s_Norm3(SVector3(-s_Tan.y, s_Tan.x, 0.0f), s_B)) {
                s_B = SVector3(1.0f, 0.0f, 0.0f);
            }
        }
        if (i > 0 && s_Dot3(s_B, s_Side[i - 1]) < 0.0f) {
            s_B = SVector3(-s_B.x, -s_B.y, -s_B.z);
        }
        s_Side[i] = s_B;

        // Keep Bond's body & near-lens region clean: smoothly fade in 1.35m..2.65m ahead of Bond's feet.
        const float s_StartFade = std::clamp((s_CumDist[i] - 1.35f) / 1.30f, 0.0f, 1.0f);
        const float s_CamFade = s_HasCam ? std::clamp((s_CamDist - 2.35f) / 1.45f, 0.0f, 1.0f) : 1.0f;
        const float s_EndFade = (s_TotalDist > 3.0f) ? std::clamp((s_TotalDist - s_CumDist[i]) / 0.35f, 0.28f, 1.0f) : 1.0f;

        // Focus local floor & near route so upper/lower floor paths don't visually clutter foreground walls/doors under DLSS.
        float s_LocalFocus = 1.0f;
        if (m_GuidePathFocusNearby) {
            float s_DistFocus = 1.0f;
            if (s_CumDist[i] > 14.0f) {
                if (s_CumDist[i] < 26.0f) {
                    const float t = (s_CumDist[i] - 14.0f) / 12.0f;
                    s_DistFocus = 1.0f - t * 0.84f;
                }
                else if (s_CumDist[i] < 38.0f) {
                    const float t = (s_CumDist[i] - 26.0f) / 12.0f;
                    s_DistFocus = 0.16f * (1.0f - t);
                }
                else {
                    s_DistFocus = 0.0f;
                }
            }

            const float s_FloorDz = std::fabs(s_Path.m_Points[i].z - s_Path.m_PlayerPos.z);
            float s_FloorFocus = 1.0f;
            if (s_FloorDz > 2.4f) {
                const float t = std::clamp((s_FloorDz - 2.4f) / 1.4f, 0.0f, 1.0f);
                s_FloorFocus = 1.0f - t * 0.90f;
            }
            s_LocalFocus = s_DistFocus * s_FloorFocus;
        }

        s_Fade[i] = s_StartFade * s_CamFade * s_EndFade * s_LocalFocus;

        s_WidthScale[i] = s_HasCam ? std::clamp(0.74f + s_CamDist * 0.013f, 0.74f, 1.60f) : 1.0f;
    }

    // 1) Draw sleek continuous glowing 3D holographic ribbon (outer soft halo + crisp luminous core).
    for (size_t i = 0; i + 1 < s_PtCount; ++i) {
        const SVector3& s_A = s_Path.m_Points[i];
        const SVector3& s_B = s_Path.m_Points[i + 1];
        if (Distance3D(s_A, s_B) < 0.03f) {
            continue;
        }

        const float s_FadeA = s_Fade[i];
        const float s_FadeB = s_Fade[i + 1];
        if (s_FadeA <= 0.01f && s_FadeB <= 0.01f) {
            continue;
        }

        const float s_HaloWA = 0.080f * s_WidthScale[i];
        const float s_HaloWB = 0.080f * s_WidthScale[i + 1];
        const SVector3 s_HOffA = s_Side[i] * s_HaloWA;
        const SVector3 s_HOffB = s_Side[i + 1] * s_HaloWB;
        const SVector4 s_HaloColA(s_Cat.x, s_Cat.y, s_Cat.z, 0.20f * s_BaseAlpha * s_FadeA);
        const SVector4 s_HaloColB(s_Cat.x, s_Cat.y, s_Cat.z, 0.20f * s_BaseAlpha * s_FadeB);
        p_Renderer->DrawQuad3D(
            s_A - s_HOffA, s_HaloColA,
            s_A + s_HOffA, s_HaloColA,
            s_B + s_HOffB, s_HaloColB,
            s_B - s_HOffB, s_HaloColB
        );

        const float s_CoreWA = 0.028f * s_WidthScale[i];
        const float s_CoreWB = 0.028f * s_WidthScale[i + 1];
        const SVector3 s_COffA = s_Side[i] * s_CoreWA;
        const SVector3 s_COffB = s_Side[i + 1] * s_CoreWB;
        const SVector3 s_LiftA = s_ToCam[i] * 0.008f;
        const SVector3 s_LiftB = s_ToCam[i + 1] * 0.008f;
        const SVector4 s_CoreColA(
            std::min(1.0f, s_Cat.x * 0.85f + 0.18f),
            std::min(1.0f, s_Cat.y * 0.85f + 0.18f),
            std::min(1.0f, s_Cat.z * 0.85f + 0.18f),
            0.66f * s_BaseAlpha * s_FadeA
        );
        const SVector4 s_CoreColB(
            std::min(1.0f, s_Cat.x * 0.85f + 0.18f),
            std::min(1.0f, s_Cat.y * 0.85f + 0.18f),
            std::min(1.0f, s_Cat.z * 0.85f + 0.18f),
            0.66f * s_BaseAlpha * s_FadeB
        );
        p_Renderer->DrawQuad3D(
            s_A - s_COffA + s_LiftA, s_CoreColA,
            s_A + s_COffA + s_LiftA, s_CoreColA,
            s_B + s_COffB + s_LiftB, s_CoreColB,
            s_B - s_COffB + s_LiftB, s_CoreColB
        );
    }

    // 2) Draw animated scrolling directional 3D chevrons aligned to the camera-facing ribbon.
    if (m_GuidePathAnimatedArrows && s_TotalDist > 2.2f) {
        constexpr float k_Spacing = 2.4f;
        constexpr float k_Speed = 2.3f;
        const float s_Phase = std::fmod(s_TimeSec * k_Speed, k_Spacing);

        float s_NextArrowDist = 1.85f + s_Phase;

        for (size_t i = 0; i + 1 < s_PtCount; ++i) {
            const SVector3& s_A = s_Path.m_Points[i];
            const SVector3& s_B = s_Path.m_Points[i + 1];
            const float s_SegStartDist = s_CumDist[i];
            const float s_SegEndDist = s_CumDist[i + 1];
            const float s_SegLen = s_SegEndDist - s_SegStartDist;
            if (s_SegLen < 0.05f) {
                continue;
            }

            const SVector3 s_Fwd = (s_B - s_A) * (1.0f / s_SegLen);

            while (s_NextArrowDist < s_SegEndDist && s_NextArrowDist < s_TotalDist - 0.65f) {
                const float s_T = (s_NextArrowDist - s_SegStartDist) / s_SegLen;
                const float s_ArrowFade = s_Fade[i] + (s_Fade[i + 1] - s_Fade[i]) * s_T;
                if (s_ArrowFade > 0.20f) {
                    const float s_Scale = s_WidthScale[i] + (s_WidthScale[i + 1] - s_WidthScale[i]) * s_T;
                    SVector3 s_Right = s_Side[i] * (1.0f - s_T) + s_Side[i + 1] * s_T;
                    if (!s_Norm3(s_Right, s_Right)) {
                        s_Right = s_Side[i];
                    }
                    SVector3 s_ViewLift = s_ToCam[i] * (1.0f - s_T) + s_ToCam[i + 1] * s_T;
                    s_Norm3(s_ViewLift, s_ViewLift);

                    const SVector3 s_Tip(
                        s_A.x + (s_B.x - s_A.x) * s_T + s_ViewLift.x * 0.022f,
                        s_A.y + (s_B.y - s_A.y) * s_T + s_ViewLift.y * 0.022f,
                        s_A.z + (s_B.z - s_A.z) * s_T + s_ViewLift.z * 0.022f
                    );

                    const SVector3 s_Back = s_Tip - s_Fwd * (0.17f * s_Scale);
                    const SVector3 s_LeftWing = s_Back - s_Right * (0.115f * s_Scale);
                    const SVector3 s_RightWing = s_Back + s_Right * (0.115f * s_Scale);
                    const SVector3 s_InnerTip = s_Tip - s_Fwd * (0.065f * s_Scale);

                    const SVector4 s_ChevronCol(1.0f, 1.0f, 1.0f, 0.86f * s_BaseAlpha * s_ArrowFade);
                    const SVector4 s_TailCol(s_Cat.x, s_Cat.y, s_Cat.z, 0.62f * s_BaseAlpha * s_ArrowFade);

                    p_Renderer->DrawTriangle3D(s_Tip, s_ChevronCol, s_LeftWing, s_TailCol, s_InnerTip, s_ChevronCol);
                    p_Renderer->DrawTriangle3D(s_Tip, s_ChevronCol, s_InnerTip, s_ChevronCol, s_RightWing, s_TailCol);
                }

                s_NextArrowDist += k_Spacing;
            }
        }
    }

    // 3) Destination floor ring at walkable endpoint (or in front of first locked door).
    const SVector3& s_EndPt = s_Path.m_Points.back();
    float s_RingFocus = 1.0f;
    if (m_GuidePathFocusNearby) {
        const float s_EndDz = std::fabs(s_EndPt.z - s_Path.m_PlayerPos.z);
        const float s_FloorF = (s_EndDz > 2.6f) ? std::max(0.22f, 1.0f - (s_EndDz - 2.6f) * 0.45f) : 1.0f;
        const float s_DistF = (s_TotalDist > 22.0f) ? std::max(0.25f, 1.0f - (s_TotalDist - 22.0f) / 28.0f) : 1.0f;
        s_RingFocus = s_FloorF * s_DistF;
    }
    const float s_Pulse = 1.0f + 0.12f * std::sin(s_TimeSec * 4.2f);
    const float s_R0 = 0.34f * s_Pulse;
    const float s_R1 = 0.44f * s_Pulse;
    const SVector4 s_RingCol = (s_Path.m_IsPartial || s_Path.m_CrossedLockedDoor)
        ? SVector4(1.0f, 0.76f, 0.22f, 0.78f * s_BaseAlpha * s_RingFocus)
        : SVector4(s_Cat.x, s_Cat.y, s_Cat.z, 0.80f * s_BaseAlpha * s_RingFocus);

    constexpr int k_RingSegs = 16;
    constexpr float k_TwoPi = 6.2831853f;
    for (int k = 0; k < k_RingSegs; ++k) {
        const float s_A0 = (k_TwoPi * k) / k_RingSegs;
        const float s_A1 = (k_TwoPi * (k + 1)) / k_RingSegs;
        const float s_C0 = std::cos(s_A0), s_S0 = std::sin(s_A0);
        const float s_C1 = std::cos(s_A1), s_S1 = std::sin(s_A1);

        const SVector3 s_P0(s_EndPt.x + s_C0 * s_R0, s_EndPt.y + s_S0 * s_R0, s_EndPt.z + 0.02f);
        const SVector3 s_P1(s_EndPt.x + s_C0 * s_R1, s_EndPt.y + s_S0 * s_R1, s_EndPt.z + 0.02f);
        const SVector3 s_P2(s_EndPt.x + s_C1 * s_R1, s_EndPt.y + s_S1 * s_R1, s_EndPt.z + 0.02f);
        const SVector3 s_P3(s_EndPt.x + s_C1 * s_R0, s_EndPt.y + s_S1 * s_R0, s_EndPt.z + 0.02f);
        p_Renderer->DrawQuad3D(s_P0, s_RingCol, s_P1, s_RingCol, s_P2, s_RingCol, s_P3, s_RingCol);
    }
}

void StealthHUD::OnDraw3D(zknt::IDirectXTKRenderer* p_Renderer) {
    if (!p_Renderer || !m_GuidePathEnabled || !CanDrawGameplayLive()) {
        return;
    }

    GuidePathSnapshot s_Path;
    bool s_Allowed = false;
    {
        std::lock_guard s_Lock(m_StateMutex);
        s_Allowed = m_Snapshot.m_InPlayableMission || (m_Snapshot.m_IsHub && m_ShowInHub);
        s_Path = m_Snapshot.m_GuidePath;
    }

    if (!s_Allowed || !s_Path.m_Valid || s_Path.m_Points.empty()) {
        return;
    }

    const ImVec4 s_Cat = CategoryColor(s_Path.m_TargetCategory);

    // Subtle through-wall X-ray line so you can anticipate turns around corners and staircases.
    if (m_GuidePathThroughWall && s_Path.m_Points.size() >= 2) {
        float s_Accum = 0.0f;
        for (size_t i = 0; i + 1 < s_Path.m_Points.size(); ++i) {
            const SVector3& s_A = s_Path.m_Points[i];
            const SVector3& s_B = s_Path.m_Points[i + 1];
            const float s_Len = Distance3D(s_A, s_B);
            s_Accum += s_Len;
            if (s_Accum < 2.2f) {
                continue;
            }
            float s_Focus = 1.0f;
            if (m_GuidePathFocusNearby) {
                if (s_Accum > 28.0f) {
                    continue;
                }
                const float s_MidZ = 0.5f * (s_A.z + s_B.z);
                const float s_Dz = std::fabs(s_MidZ - s_Path.m_PlayerPos.z);
                const float s_FloorF = (s_Dz > 2.4f) ? std::max(0.12f, 1.0f - (s_Dz - 2.4f) * 0.55f) : 1.0f;
                const float s_DistF = (s_Accum > 14.0f) ? std::max(0.0f, 1.0f - (s_Accum - 14.0f) / 14.0f) : 1.0f;
                s_Focus = s_FloorF * s_DistF;
            }
            if (s_Focus <= 0.04f) {
                continue;
            }
            const SVector4 s_XrayCol(s_Cat.x, s_Cat.y, s_Cat.z, 0.16f * m_GuidePathOpacity * s_Focus);
            p_Renderer->DrawLine3D(s_A, s_XrayCol, s_B, s_XrayCol);
        }
    }

    auto s_DrawAmberDashed = [&](const SVector3& p_From, const SVector3& p_To, float p_AlphaScale) {
        const float s_SegDist = Distance3D(p_From, p_To);
        if (s_SegDist < 0.20f) {
            return;
        }
        constexpr float k_Dash = 0.42f;
        constexpr float k_Space = 0.32f;
        const SVector4 s_DashCol(1.0f, 0.78f, 0.26f, 0.72f * m_GuidePathOpacity * p_AlphaScale);
        for (float d = 0.0f; d < s_SegDist; d += (k_Dash + k_Space)) {
            const float s_T0 = d / s_SegDist;
            const float s_T1 = std::min(1.0f, (d + k_Dash) / s_SegDist);
            const SVector3 s_P0(
                p_From.x + (p_To.x - p_From.x) * s_T0,
                p_From.y + (p_To.y - p_From.y) * s_T0,
                p_From.z + (p_To.z - p_From.z) * s_T0
            );
            const SVector3 s_P1(
                p_From.x + (p_To.x - p_From.x) * s_T1,
                p_From.y + (p_To.y - p_From.y) * s_T1,
                p_From.z + (p_To.z - p_From.z) * s_T1
            );
            p_Renderer->DrawLine3D(s_P0, s_DashCol, s_P1, s_DashCol);
        }
    };

    // Continuation behind a locked door / blocker rendered as amber dashed segments.
    if (s_Path.m_CrossedLockedDoor && s_Path.m_LockedTailPoints.size() >= 2) {
        float s_TailAccum = 0.0f;
        for (size_t i = 0; i + 1 < s_Path.m_LockedTailPoints.size(); ++i) {
            const SVector3& s_A = s_Path.m_LockedTailPoints[i];
            const SVector3& s_B = s_Path.m_LockedTailPoints[i + 1];
            s_TailAccum += Distance3D(s_A, s_B);
            if (m_GuidePathFocusNearby && s_TailAccum > 20.0f) {
                break;
            }
            const float s_Alpha = m_GuidePathFocusNearby ? std::clamp(1.0f - (s_TailAccum / 22.0f) * 0.7f, 0.22f, 0.85f) : 0.85f;
            s_DrawAmberDashed(s_A, s_B, s_Alpha);
        }
    }

    // If the collectible is unreachable on walkable navmesh (climb / vent / behind glass), draw amber dashed jump line.
    if (s_Path.m_IsPartial) {
        const SVector3& s_From = (!s_Path.m_LockedTailPoints.empty()) ? s_Path.m_LockedTailPoints.back() : s_Path.m_Points.back();
        const float s_Gap = Distance3D(s_From, s_Path.m_GoalPos);
        if (s_Gap > 0.35f) {
            const float s_Alpha = (m_GuidePathFocusNearby && s_Gap > 24.0f) ? 0.35f : 0.85f;
            s_DrawAmberDashed(s_From, s_Path.m_GoalPos, s_Alpha);
        }
    }
}

void StealthHUD::DrawCollectibleRadar(zknt::IImGuiRenderer* p_Renderer, const StealthSnapshot& p_Snap) {
    const ImGuiViewport* s_Viewport = ImGui::GetMainViewport();
    if (!s_Viewport || p_Snap.m_Collectibles.empty()) {
        return;
    }

    ImDrawList* s_DrawList = ImGui::GetBackgroundDrawList();
    if (!s_DrawList) {
        return;
    }

    const float s_W = s_Viewport->Size.x;
    const float s_H = s_Viewport->Size.y;
    const float s_Left = s_Viewport->Pos.x;
    const float s_Top = s_Viewport->Pos.y;
    const float s_CenterX = s_Left + s_W * 0.5f;
    const float s_CenterY = s_Top + s_H * 0.5f;
    const float s_DpiScale = std::clamp(s_H / 1080.0f, 0.85f, 2.2f) * m_RadarMarkerScale;
    const float s_Margin = 42.0f * s_DpiScale;

    ImFont* s_Font = p_Renderer->GetBoldFont();
    const float s_FontSize = 16.0f * s_DpiScale;

    SVector3 s_CamPos{};
    SMatrix s_CamMat{};
    bool s_HasCamMat = false;
    if (auto* s_Cam = SDK()->Functions()->GetCurrentCamera->Call()) {
        if (SafeReadSpatialMatrix(s_Cam, &s_CamMat)) {
            s_CamPos = {s_CamMat.Trans.x, s_CamMat.Trans.y, s_CamMat.Trans.z};
            s_HasCamMat = true;
        }
    }

    for (const auto& s_Item : p_Snap.m_Collectibles) {
        if (!s_Item.m_HasSpatial) {
            continue;
        }
        const bool s_IsRemaining = IsCollectibleRemaining(s_Item);
        if (m_RadarHideInactive && !s_IsRemaining) {
            continue;
        }
        if (!IsCategoryEnabled(s_Item.m_Category)) {
            continue;
        }
        if (s_Item.m_Distance >= 0.0f && s_Item.m_Distance > m_RadarMaxDistance) {
            continue;
        }

        // Float beacon slightly above desks/items and project base for a subtle locator stem.
        const SVector3 s_BasePos = s_Item.m_WorldPos;
        const SVector3 s_TargetPos{s_BasePos.x, s_BasePos.y, s_BasePos.z + 0.38f};

        SVector2 s_Screen{};
        const bool s_InFront = SDK()->WorldToScreen(s_TargetPos, s_Screen);
        const bool s_OnScreen = s_InFront && s_Screen.x >= s_Left + 10.0f && s_Screen.x <= s_Left + s_W - 10.0f
                                && s_Screen.y >= s_Top + 10.0f && s_Screen.y <= s_Top + s_H - 10.0f;

        const ImVec4 s_BaseCol = CategoryColor(s_Item.m_Category);
        const float s_DistRatio = (s_Item.m_Distance >= 0.0f && m_RadarMaxDistance > 1.0f)
                                      ? std::clamp(1.0f - (s_Item.m_Distance / m_RadarMaxDistance) * 0.42f, 0.48f, 1.0f)
                                      : 1.0f;
        const float s_DistScale = (s_Item.m_Distance >= 0.0f && s_Item.m_Distance > 55.0f) ? 0.85f : 1.0f;
        const float s_Alpha = m_RadarOpacity * s_DistRatio * (s_IsRemaining ? 1.0f : 0.40f);

        const ImU32 s_FillCol = ImGui::GetColorU32(ImVec4(s_BaseCol.x, s_BaseCol.y, s_BaseCol.z, s_Alpha));
        const ImU32 s_GlowCol = ImGui::GetColorU32(ImVec4(s_BaseCol.x, s_BaseCol.y, s_BaseCol.z, s_Alpha * 0.34f));
        const ImU32 s_BorderCol = ImGui::GetColorU32(ImVec4(0.03f, 0.04f, 0.06f, s_Alpha * 0.96f));
        const ImU32 s_TextCol = ImGui::GetColorU32(ImVec4(0.98f, 0.99f, 1.0f, s_Alpha));
        const ImU32 s_ShadowCol = ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, s_Alpha * 0.88f));

        if (s_OnScreen) {
            const float s_R = 8.5f * s_DpiScale * s_DistScale;
            const float s_ItemFontSize = s_FontSize * s_DistScale;
            const ImVec2 s_P(s_Screen.x, s_Screen.y);

            // Subtle locator stem down to exact object position when within 35m.
            SVector2 s_BaseScreen{};
            if (s_Item.m_Distance >= 0.0f && s_Item.m_Distance < 35.0f && SDK()->WorldToScreen(s_BasePos, s_BaseScreen)) {
                s_DrawList->AddLine(
                    ImVec2(s_P.x, s_P.y + s_R), ImVec2(s_BaseScreen.x, s_BaseScreen.y),
                    ImGui::GetColorU32(ImVec4(s_BaseCol.x, s_BaseCol.y, s_BaseCol.z, s_Alpha * 0.65f)), 1.6f * s_DpiScale
                );
                s_DrawList->AddCircleFilled(ImVec2(s_BaseScreen.x, s_BaseScreen.y), 2.5f * s_DpiScale, s_FillCol, 12);
            }

            // Soft outer halo + crisp high-contrast diamond icon
            s_DrawList->AddCircleFilled(s_P, s_R * 1.75f, s_GlowCol, 24);

            const ImVec2 s_Diamond[4] = {
                {s_P.x, s_P.y - s_R},
                {s_P.x + s_R, s_P.y},
                {s_P.x, s_P.y + s_R},
                {s_P.x - s_R, s_P.y},
            };
            s_DrawList->AddConvexPolyFilled(s_Diamond, 4, s_FillCol);
            s_DrawList->AddPolyline(s_Diamond, 4, s_BorderCol, ImDrawFlags_Closed, 2.0f * s_DpiScale);
            s_DrawList->AddCircleFilled(s_P, s_R * 0.30f, ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, s_Alpha * 0.95f)), 12);

            std::string s_Label = CategoryTag(s_Item.m_Category);
            if (m_RadarShowDistance && s_Item.m_Distance >= 0.0f) {
                char s_DistBuf[24];
                std::snprintf(s_DistBuf, sizeof(s_DistBuf), " %.0fm", s_Item.m_Distance);
                s_Label += s_DistBuf;
            }
            if (m_RadarShowName && !s_Item.m_DisplayTitle.empty()) {
                s_Label += " | ";
                s_Label += s_Item.m_DisplayTitle;
            }

            const ImVec2 s_TextSize = s_Font->CalcTextSizeA(s_ItemFontSize, FLT_MAX, 0.0f, s_Label.c_str());
            const ImVec2 s_TextPos(s_P.x - s_TextSize.x * 0.5f, s_P.y - s_R - s_TextSize.y - 5.0f * s_DpiScale);

            const ImVec2 s_BgMin(s_TextPos.x - 5.5f * s_DpiScale, s_TextPos.y - 2.0f * s_DpiScale);
            const ImVec2 s_BgMax(s_TextPos.x + s_TextSize.x + 5.5f * s_DpiScale, s_TextPos.y + s_TextSize.y + 2.0f * s_DpiScale);
            s_DrawList->AddRectFilled(s_BgMin, s_BgMax, ImGui::GetColorU32(ImVec4(0.04f, 0.06f, 0.09f, s_Alpha * 0.78f)), 4.0f * s_DpiScale);
            s_DrawList->AddRect(s_BgMin, s_BgMax, ImGui::GetColorU32(ImVec4(s_BaseCol.x, s_BaseCol.y, s_BaseCol.z, s_Alpha * 0.75f)), 4.0f * s_DpiScale, 0, 1.2f);
            s_DrawList->AddText(s_Font, s_ItemFontSize, ImVec2(s_TextPos.x + 1.0f, s_TextPos.y + 1.0f), s_ShadowCol, s_Label.c_str());
            s_DrawList->AddText(s_Font, s_ItemFontSize, s_TextPos, s_TextCol, s_Label.c_str());
        }
        else if (m_RadarShowOffscreenArrows && s_HasCamMat && s_Item.m_Distance >= 0.0f && s_Item.m_Distance <= m_RadarOffscreenMaxDistance) {
            const SVector3 s_ToTarget{
                s_TargetPos.x - s_CamPos.x,
                s_TargetPos.y - s_CamPos.y,
                s_TargetPos.z - s_CamPos.z
            };
            const float s_Right = s_ToTarget.x * s_CamMat.XAxis.x + s_ToTarget.y * s_CamMat.XAxis.y + s_ToTarget.z * s_CamMat.XAxis.z;
            const float s_Up = s_ToTarget.x * s_CamMat.YAxis.x + s_ToTarget.y * s_CamMat.YAxis.y + s_ToTarget.z * s_CamMat.YAxis.z;

            float s_DirX = s_Right;
            float s_DirY = -s_Up;
            const float s_Len = std::sqrt(s_DirX * s_DirX + s_DirY * s_DirY);
            if (s_Len < 0.001f) {
                s_DirX = 0.0f;
                s_DirY = 1.0f;
            }
            else {
                s_DirX /= s_Len;
                s_DirY /= s_Len;
            }

            const float s_HalfW = s_W * 0.5f - s_Margin;
            const float s_HalfH = s_H * 0.5f - s_Margin;
            const float s_ScaleX = std::fabs(s_DirX) > 0.0001f ? (s_HalfW / std::fabs(s_DirX)) : FLT_MAX;
            const float s_ScaleY = std::fabs(s_DirY) > 0.0001f ? (s_HalfH / std::fabs(s_DirY)) : FLT_MAX;
            const float s_EdgeT = std::min(s_ScaleX, s_ScaleY);

            const ImVec2 s_EdgePos(s_CenterX + s_DirX * s_EdgeT, s_CenterY + s_DirY * s_EdgeT);
            const float s_ArrowSize = 9.5f * s_DpiScale;
            const float s_PerpX = -s_DirY;
            const float s_PerpY = s_DirX;

            const ImVec2 s_Tip(s_EdgePos.x + s_DirX * s_ArrowSize, s_EdgePos.y + s_DirY * s_ArrowSize);
            const ImVec2 s_LeftWing(
                s_EdgePos.x - s_DirX * s_ArrowSize * 0.6f + s_PerpX * s_ArrowSize * 0.72f,
                s_EdgePos.y - s_DirY * s_ArrowSize * 0.6f + s_PerpY * s_ArrowSize * 0.72f
            );
            const ImVec2 s_RightWing(
                s_EdgePos.x - s_DirX * s_ArrowSize * 0.6f - s_PerpX * s_ArrowSize * 0.72f,
                s_EdgePos.y - s_DirY * s_ArrowSize * 0.6f - s_PerpY * s_ArrowSize * 0.72f
            );

            s_DrawList->AddTriangleFilled(s_Tip, s_LeftWing, s_RightWing, s_FillCol);
            s_DrawList->AddTriangle(s_Tip, s_LeftWing, s_RightWing, s_BorderCol, 1.8f * s_DpiScale);

            if (m_RadarShowDistance) {
                char s_DistBuf[32];
                std::snprintf(s_DistBuf, sizeof(s_DistBuf), "%s %.0fm", CategoryTag(s_Item.m_Category), s_Item.m_Distance);
                const float s_SubFont = s_FontSize * 0.85f;
                const ImVec2 s_TSize = s_Font->CalcTextSizeA(s_SubFont, FLT_MAX, 0.0f, s_DistBuf);
                const ImVec2 s_TPos(
                    s_EdgePos.x - s_DirX * (s_ArrowSize + 18.0f * s_DpiScale) - s_TSize.x * 0.5f,
                    s_EdgePos.y - s_DirY * (s_ArrowSize + 14.0f * s_DpiScale) - s_TSize.y * 0.5f
                );
                s_DrawList->AddRectFilled(
                    ImVec2(s_TPos.x - 4.0f, s_TPos.y - 1.5f),
                    ImVec2(s_TPos.x + s_TSize.x + 4.0f, s_TPos.y + s_TSize.y + 1.5f),
                    ImGui::GetColorU32(ImVec4(0.04f, 0.06f, 0.09f, s_Alpha * 0.72f)), 3.0f
                );
                s_DrawList->AddText(s_Font, s_SubFont, ImVec2(s_TPos.x + 1.0f, s_TPos.y + 1.0f), s_ShadowCol, s_DistBuf);
                s_DrawList->AddText(s_Font, s_SubFont, s_TPos, s_TextCol, s_DistBuf);
            }
        }
    }
}

void StealthHUD::DrawStealthOverlay(zknt::IImGuiRenderer* p_Renderer, const StealthSnapshot& p_Snap) {
    const ImGuiViewport* s_Viewport = ImGui::GetMainViewport();
    if (!s_Viewport) {
        return;
    }

    ImVec2 s_Pos;
    ImVec2 s_Pivot;
    switch (static_cast<EHudAnchor>(m_Anchor)) {
    case EHudAnchor::TopLeft:
        s_Pos = {s_Viewport->WorkPos.x + m_OffsetX, s_Viewport->WorkPos.y + m_OffsetY};
        s_Pivot = {0.0f, 0.0f};
        break;
    case EHudAnchor::TopRight:
        s_Pos = {s_Viewport->WorkPos.x + s_Viewport->WorkSize.x - m_OffsetX, s_Viewport->WorkPos.y + m_OffsetY};
        s_Pivot = {1.0f, 0.0f};
        break;
    case EHudAnchor::BottomLeft:
        s_Pos = {s_Viewport->WorkPos.x + m_OffsetX, s_Viewport->WorkPos.y + s_Viewport->WorkSize.y - m_OffsetY};
        s_Pivot = {0.0f, 1.0f};
        break;
    case EHudAnchor::BottomRight:
    default:
        s_Pos = {
            s_Viewport->WorkPos.x + s_Viewport->WorkSize.x - m_OffsetX,
            s_Viewport->WorkPos.y + s_Viewport->WorkSize.y - m_OffsetY
        };
        s_Pivot = {1.0f, 1.0f};
        break;
    }

    ImVec4 s_AccentColor;
    switch (p_Snap.m_Grade) {
    case EStealthGrade::Clean:
        s_AccentColor = ImVec4(0.18f, 0.86f, 0.45f, 1.0f);
        break;
    case EStealthGrade::Caution:
        s_AccentColor = ImVec4(0.98f, 0.74f, 0.16f, 1.0f);
        break;
    case EStealthGrade::Compromised:
    default:
        s_AccentColor = ImVec4(0.95f, 0.24f, 0.24f, 1.0f);
        break;
    }

    ImGui::SetNextWindowPos(s_Pos, ImGuiCond_Always, s_Pivot);
    ImGui::SetNextWindowBgAlpha(0.78f * m_HudOpacity);

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, m_HudOpacity);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f * m_HudScale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * m_HudScale, 8.0f * m_HudScale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.2f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.10f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(s_AccentColor.x, s_AccentColor.y, s_AccentColor.z, 0.75f));

    constexpr ImGuiWindowFlags s_Flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
                                         | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs
                                         | ImGuiWindowFlags_NoMove;

    if (ImGui::Begin("##StealthHUDOverlay", nullptr, s_Flags)) {
        ImGui::SetWindowFontScale(m_HudScale);

        ImDrawList* s_DrawList = ImGui::GetWindowDrawList();
        const ImVec2 s_Cursor = ImGui::GetCursorScreenPos();
        const float s_Radius = 6.5f * m_HudScale;
        const float s_LineHeight = ImGui::GetTextLineHeight();
        const ImVec2 s_Center(s_Cursor.x + s_Radius + 1.0f, s_Cursor.y + s_LineHeight * 0.5f);

        const ImU32 s_GlowCol = ImGui::GetColorU32(ImVec4(s_AccentColor.x, s_AccentColor.y, s_AccentColor.z, 0.28f));
        const ImU32 s_DotCol = ImGui::GetColorU32(s_AccentColor);
        s_DrawList->AddCircleFilled(s_Center, s_Radius * 1.65f, s_GlowCol, 24);
        s_DrawList->AddCircleFilled(s_Center, s_Radius, s_DotCol, 24);

        ImGui::Dummy(ImVec2(s_Radius * 2.5f + 4.0f * m_HudScale, s_LineHeight));
        ImGui::SameLine();

        ImGui::PushFont(p_Renderer->GetBoldFont());
        ImGui::TextColored(s_AccentColor, "%s", p_Snap.m_LiveSubState.c_str());
        ImGui::PopFont();

        if (!m_CompactMode) {
            if (m_ShowTimer && p_Snap.m_InPlayableMission) {
                ImGui::SameLine(0.0f, 12.0f * m_HudScale);
                ImGui::TextColored(ImVec4(0.82f, 0.86f, 0.90f, 0.92f), "%s", FormatDuration(p_Snap.m_RunElapsedSec).c_str());
            }

            if (m_ShowModeBadge && !p_Snap.m_ModeTag.empty()) {
                ImGui::SameLine(0.0f, 10.0f * m_HudScale);
                ImGui::TextColored(ImVec4(0.55f, 0.65f, 0.75f, 0.85f), "[%s]", p_Snap.m_ModeTag.c_str());
            }

            if (m_ShowSubDetails) {
                if (p_Snap.m_Grade == EStealthGrade::Compromised && !p_Snap.m_CompromiseReason.empty()) {
                    ImGui::TextColored(
                        ImVec4(0.96f, 0.62f, 0.62f, 0.95f), "%s @ %s", p_Snap.m_CompromiseReason.c_str(),
                        FormatDuration(p_Snap.m_CompromiseTimeSec).c_str()
                    );
                    const int32_t s_CombatCount = std::max(p_Snap.m_NpcsInCombat, p_Snap.m_EspionageCombatants);
                    if (s_CombatCount > 0) {
                        ImGui::SameLine(0.0f, 8.0f * m_HudScale);
                        ImGui::TextColored(ImVec4(0.98f, 0.42f, 0.36f, 0.95f), "(%d hostile)", s_CombatCount);
                    }
                }
                else if (p_Snap.m_ConfrontationPct > 0.01f) {
                    const float s_Norm = p_Snap.m_ConfrontationPct > 1.0f ? (p_Snap.m_ConfrontationPct / 100.0f) : p_Snap.m_ConfrontationPct;
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, s_AccentColor);
                    ImGui::ProgressBar(std::clamp(s_Norm, 0.0f, 1.0f), ImVec2(180.0f * m_HudScale, 6.0f * m_HudScale), "");
                    ImGui::PopStyleColor();
                }
                else if (p_Snap.m_InEspionageArea && p_Snap.m_Grade == EStealthGrade::Clean) {
                    ImGui::TextColored(ImVec4(0.58f, 0.82f, 0.68f, 0.85f), "Tactical Espionage Zone");
                }
            }

            if (m_RadarEnabled && m_ShowCollectibleCounterOnPill && p_Snap.m_InPlayableMission) {
                if (p_Snap.m_ActiveCollectiblesInScene > 0) {
                    ImGui::TextColored(
                        ImVec4(0.96f, 0.82f, 0.36f, 0.92f),
                        "Collectibles: %d nearby / %d loaded",
                        p_Snap.m_CollectiblesInRange, p_Snap.m_ActiveCollectiblesInScene
                    );
                }
            }

            if (m_GuidePathEnabled && p_Snap.m_GuidePath.m_Valid && p_Snap.m_InPlayableMission) {
                const auto& s_Gp = p_Snap.m_GuidePath;
                const ImVec4 s_Col = CategoryColor(s_Gp.m_TargetCategory);
                char s_IdxTag[32] = "";
                if (s_Gp.m_EligibleCount > 1 && s_Gp.m_TargetIndex > 0) {
                    if (s_Gp.m_IsPinned) {
                        std::snprintf(s_IdxTag, sizeof(s_IdxTag), " [%d/%d PIN]", s_Gp.m_TargetIndex, s_Gp.m_EligibleCount);
                    }
                    else {
                        std::snprintf(s_IdxTag, sizeof(s_IdxTag), " [%d/%d]", s_Gp.m_TargetIndex, s_Gp.m_EligibleCount);
                    }
                }
                if (s_Gp.m_CrossedLockedDoor) {
                    ImGui::TextColored(
                        ImVec4(1.0f, 0.78f, 0.28f, 0.94f),
                        "Route%s: %s %.0fm (locked door)",
                        s_IdxTag,
                        CategoryTag(s_Gp.m_TargetCategory),
                        s_Gp.m_WalkDistance
                    );
                }
                else if (s_Gp.m_IsPartial) {
                    ImGui::TextColored(
                        ImVec4(s_Col.x, s_Col.y, s_Col.z, 0.92f),
                        "Route%s: %s %.0fm (%.0fm walk + gap)",
                        s_IdxTag,
                        CategoryTag(s_Gp.m_TargetCategory),
                        s_Gp.m_StraightDistance,
                        s_Gp.m_WalkDistance
                    );
                }
                else {
                    ImGui::TextColored(
                        ImVec4(s_Col.x, s_Col.y, s_Col.z, 0.92f),
                        "Route%s: %s %.0fm walk",
                        s_IdxTag,
                        CategoryTag(s_Gp.m_TargetCategory),
                        s_Gp.m_WalkDistance
                    );
                }
            }
        }
    }
    ImGui::End();

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(4);
}

void StealthHUD::DrawSettingsWindow(zknt::IImGuiRenderer* p_Renderer, const StealthSnapshot& p_Snap) {
    ImGui::SetNextWindowSize(ImVec2(720, 620), ImGuiCond_FirstUseEver);

    ImGui::PushFont(p_Renderer->GetBlackFont());
    const bool s_Open = ImGui::Begin(ICON_MD_VISIBILITY " Stealth HUD & Collectible Radar", &m_ShowSettingsWindow);
    ImGui::PushFont(p_Renderer->GetRegularFont());

    if (s_Open && ImGui::BeginTabBar("StealthHudTabs")) {
        if (ImGui::BeginTabItem("Stealth Indicator")) {
            bool s_Dirty = false;

            s_Dirty |= ImGui::Checkbox("Enable Stealth HUD Overlay (Hotkey: F7)", &m_HudEnabled);
            s_Dirty |= ImGui::Checkbox("Compact Mode (dot + status only)", &m_CompactMode);
            s_Dirty |= ImGui::Checkbox("Show Run Timer", &m_ShowTimer);
            s_Dirty |= ImGui::Checkbox("Show Mode Badge (Campaign / TacSim)", &m_ShowModeBadge);
            s_Dirty |= ImGui::Checkbox("Show Compromise Reason & Details", &m_ShowSubDetails);
            s_Dirty |= ImGui::Checkbox("Show Nearby Collectible Counter on HUD Pill", &m_ShowCollectibleCounterOnPill);

            ImGui::Separator();
            ImGui::Text("Visibility & Reset Rules");
            s_Dirty |= ImGui::Checkbox("Show in Campaign", &m_ShowInCampaign);
            s_Dirty |= ImGui::Checkbox("Show in TacSim (Operations / Escalations)", &m_ShowInTacSim);
            s_Dirty |= ImGui::Checkbox("Show in MI6 Hub", &m_ShowInHub);
            s_Dirty |= ImGui::Checkbox("Auto-Hide HUD & Radar During Cutscenes", &m_HideInCutscenes);
            s_Dirty |= ImGui::Checkbox("Auto-Reset on Checkpoint Reload", &m_ResetOnCheckpoint);

            ImGui::Separator();
            ImGui::Text("Position & Style");
            constexpr const char* s_Anchors[] = {"Top-Left", "Top-Right", "Bottom-Left", "Bottom-Right"};
            if (ImGui::Combo("Screen Anchor", &m_Anchor, s_Anchors, IM_ARRAYSIZE(s_Anchors))) {
                s_Dirty = true;
            }
            s_Dirty |= ImGui::SliderFloat("Offset X", &m_OffsetX, 0.0f, 400.0f, "%.0f px");
            s_Dirty |= ImGui::SliderFloat("Offset Y", &m_OffsetY, 0.0f, 400.0f, "%.0f px");
            s_Dirty |= ImGui::SliderFloat("Scale", &m_HudScale, 0.7f, 2.0f, "%.2fx");
            s_Dirty |= ImGui::SliderFloat("Opacity", &m_HudOpacity, 0.25f, 1.0f, "%.2f");

            if (s_Dirty) {
                SaveSettings();
            }

            ImGui::Separator();
            if (ImGui::Button("Reset Run Status (Green)")) {
                m_RequestManualReset.store(true, std::memory_order_release);
            }
            ImGui::SameLine();
            if (ImGui::Button("Re-init Engine Probes")) {
                m_RequestRespawnProbes.store(true, std::memory_order_release);
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Collectible Radar")) {
            bool s_Dirty = false;
            bool s_NeedRescan = false;

            s_Dirty |= ImGui::Checkbox("Enable On-Screen Collectible Markers (Hotkey: F6)", &m_RadarEnabled);
            s_Dirty |= ImGui::Checkbox("Show Distance (meters)", &m_RadarShowDistance);
            s_Dirty |= ImGui::Checkbox("Show Collectible ID / Title", &m_RadarShowName);
            s_Dirty |= ImGui::Checkbox("Show Off-Screen Edge Arrows", &m_RadarShowOffscreenArrows);
            s_Dirty |= ImGui::Checkbox("Hide Inactive / Already Picked-Up Entities", &m_RadarHideInactive);
            if (ImGui::Checkbox("Also Include Unlockable Interactions (broader scan)", &m_RadarIncludeUnlockables)) {
                s_Dirty = true;
                s_NeedRescan = true;
            }

            ImGui::Separator();
            s_Dirty |= ImGui::SliderFloat("Max Marker Distance", &m_RadarMaxDistance, 10.0f, 300.0f, "%.0f m");
            s_Dirty |= ImGui::SliderFloat("Off-Screen Arrow Range", &m_RadarOffscreenMaxDistance, 5.0f, 120.0f, "%.0f m");
            s_Dirty |= ImGui::SliderFloat("Marker Scale", &m_RadarMarkerScale, 0.6f, 2.0f, "%.2fx");
            s_Dirty |= ImGui::SliderFloat("Marker Opacity", &m_RadarOpacity, 0.25f, 1.0f, "%.2f");

            ImGui::Separator();
            ImGui::Text("Category Filters");
            s_Dirty |= ImGui::Checkbox("Playing Cards", &m_FilterCards);
            ImGui::SameLine();
            s_Dirty |= ImGui::Checkbox("Intel (MI6 Files)", &m_FilterIntel);
            ImGui::SameLine();
            s_Dirty |= ImGui::Checkbox("Mementos", &m_FilterMementos);
            s_Dirty |= ImGui::Checkbox("Postcards", &m_FilterPostcards);
            ImGui::SameLine();
            s_Dirty |= ImGui::Checkbox("Legacy Items", &m_FilterLegacy);
            ImGui::SameLine();
            s_Dirty |= ImGui::Checkbox("Other / Unclassified", &m_FilterOther);

            ImGui::Separator();
            ImGui::Text("3D GPS Guide Path (Optional | F8: Toggle | F9: Next Target)");
            if (ImGui::Checkbox("Enable 3D Floor Guide Path (Hotkey: F8, default OFF)", &m_GuidePathEnabled)) {
                s_Dirty = true;
                m_RequestPathRecalc.store(true, std::memory_order_release);
            }
            s_Dirty |= ImGui::Checkbox("Subtle Through-Wall Preview Line", &m_GuidePathThroughWall);
            ImGui::SameLine();
            s_Dirty |= ImGui::Checkbox("Animated Flow Arrows", &m_GuidePathAnimatedArrows);
            if (ImGui::Checkbox("Avoid Locked Doors & Dynamic Obstacles", &m_GuidePathAvoidObstacles)) {
                s_Dirty = true;
                m_RequestPathRecalc.store(true, std::memory_order_release);
            }
            ImGui::SameLine();
            s_Dirty |= ImGui::Checkbox("Focus Local Floor & Fade Far Turns", &m_GuidePathFocusNearby);
            s_Dirty |= ImGui::SliderFloat("Guide Path Opacity", &m_GuidePathOpacity, 0.25f, 1.0f, "%.2f");

            const auto& s_Gp = p_Snap.m_GuidePath;
            ImGui::TextDisabled(
                "NavMesh: %zu tiles, %zu polys (%zu stitched) | Doors: %zu (%zu locked) | Route: %s",
                s_Gp.m_NavStats.m_LoadedTiles, s_Gp.m_NavStats.m_NodeCount, s_Gp.m_NavStats.m_StitchedEdges,
                s_Gp.m_NavStats.m_TrackedDoors, s_Gp.m_NavStats.m_LockedDoors,
                s_Gp.m_Valid ? (s_Gp.m_CrossedLockedDoor ? "Via Locked Door" : (s_Gp.m_IsPartial ? "Partial" : "Open Route")) : "Idle"
            );
            if (ImGui::Button("Next Target (F9)")) {
                if (!m_GuidePathEnabled) {
                    m_GuidePathEnabled = true;
                    SaveSettings();
                }
                m_RequestCycleGuideTarget.store(true, std::memory_order_release);
                m_RequestPathRecalc.store(true, std::memory_order_release);
            }
            ImGui::SameLine();
            if (ImGui::Button("Auto Track Nearest")) {
                m_PinnedCollectibleId.store(0, std::memory_order_release);
                m_RequestPathRecalc.store(true, std::memory_order_release);
            }
            ImGui::SameLine();
            if (ImGui::Button("Rebuild NavMesh")) {
                m_RequestNavRebuild.store(true, std::memory_order_release);
            }

            if (s_Dirty) {
                SaveSettings();
            }
            if (s_NeedRescan) {
                m_RequestCollectibleRescan.store(true, std::memory_order_release);
            }

            ImGui::Separator();
            ImGui::Text("Tracked in loaded bricks: %zu total | %d active | %d within %.0fm",
                p_Snap.m_Collectibles.size(), p_Snap.m_ActiveCollectiblesInScene, p_Snap.m_CollectiblesInRange, m_RadarMaxDistance);
            if (ImGui::Button("Rescan Collectibles Now")) {
                m_RequestCollectibleRescan.store(true, std::memory_order_release);
            }

            const uint64_t s_PinnedId = m_PinnedCollectibleId.load(std::memory_order_acquire);
            if (ImGui::BeginTable("CollectiblesTable", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 175))) {
                ImGui::TableSetupColumn("Category");
                ImGui::TableSetupColumn("Dist");
                ImGui::TableSetupColumn("Status");
                ImGui::TableSetupColumn("Route");
                ImGui::TableSetupColumn("Title / Parent");
                ImGui::TableHeadersRow();

                int s_RowIdx = 0;
                for (const auto& s_C : p_Snap.m_Collectibles) {
                    ImGui::PushID(s_RowIdx++);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(CategoryColor(s_C.m_Category), "%s", CategoryTag(s_C.m_Category));
                    ImGui::TableSetColumnIndex(1);
                    if (s_C.m_Distance >= 0.0f) {
                        ImGui::Text("%.1fm", s_C.m_Distance);
                    }
                    else {
                        ImGui::TextDisabled("-");
                    }
                    ImGui::TableSetColumnIndex(2);
                    const bool s_ColDone = (s_C.m_HasUnlockedProbe && s_C.m_IsUnlocked) || (s_C.m_HasInteractedProbe && s_C.m_HasInteracted);
                    const bool s_Rem = IsCollectibleRemaining(s_C);
                    ImGui::TextColored(
                        s_Rem ? ImVec4(0.3f, 0.9f, 0.45f, 1.0f) : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                        "%s", (s_C.m_HasUnlockedProbe || s_C.m_HasInteractedProbe || s_C.m_HasDefinition) ? (s_ColDone ? "Collected" : "Remaining") : (s_C.m_IsActive ? "Active" : "Inactive")
                    );
                    ImGui::TableSetColumnIndex(3);
                    if (s_Rem && s_C.m_HasSpatial) {
                        const bool s_IsPinned = (s_PinnedId != 0 && s_PinnedId == s_C.m_EntityId);
                        if (ImGui::SmallButton(s_IsPinned ? "Pinned" : "Guide")) {
                            m_PinnedCollectibleId.store(s_IsPinned ? 0 : s_C.m_EntityId, std::memory_order_release);
                            m_RequestPathRecalc.store(true, std::memory_order_release);
                        }
                    }
                    else {
                        ImGui::TextDisabled("-");
                    }
                    ImGui::TableSetColumnIndex(4);
                    ImGui::Text("%s [%s]", !s_C.m_DisplayTitle.empty() ? s_C.m_DisplayTitle.c_str() : s_C.m_Name.c_str(), s_C.m_ParentName.c_str());
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Diagnostics")) {
            ImGui::Text("Mode: %s | Mission: %s | Checkpoint: %s",
                p_Snap.m_ModeTag.c_str(),
                p_Snap.m_MissionTitle.empty() ? "-" : p_Snap.m_MissionTitle.c_str(),
                p_Snap.m_CheckpointTitle.empty() ? "-" : p_Snap.m_CheckpointTitle.c_str());

            if (ImGui::Button("Scan Scene Stealth / Challenge / Collectible Entities")) {
                m_RequestSceneScan.store(true, std::memory_order_release);
            }
            ImGui::SameLine();
            bool s_LogPins = m_LogFilteredPinSignals.load(std::memory_order_acquire);
            if (ImGui::Checkbox("Log Filtered Pin Signals", &s_LogPins)) {
                m_LogFilteredPinSignals.store(s_LogPins, std::memory_order_release);
            }

            ImGui::Separator();
            if (ImGui::CollapsingHeader("Live ZCL Stealth Probes", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (ImGui::BeginTable("ProbesTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 160))) {
                    ImGui::TableSetupColumn("Probe");
                    ImGui::TableSetupColumn("Status");
                    ImGui::TableSetupColumn("Value");
                    ImGui::TableSetupColumn("Properties");
                    ImGui::TableHeadersRow();

                    for (const auto& s_P : p_Snap.m_Probes) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(s_P.m_Label.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextColored(
                            s_P.m_Active ? ImVec4(0.3f, 0.9f, 0.45f, 1.0f) : ImVec4(0.7f, 0.7f, 0.7f, 1.0f),
                            "%s", s_P.m_StatusText.c_str()
                        );
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextUnformatted(s_P.m_ValueText.c_str());
                        ImGui::TableSetColumnIndex(3);
                        ImGui::TextUnformatted(s_P.m_PropertySummary.empty() ? "-" : s_P.m_PropertySummary.c_str());
                    }
                    ImGui::EndTable();
                }
            }

            if (ImGui::CollapsingHeader("Scene Scan Results")) {
                std::lock_guard s_Lock(m_DiagMutex);
                if (m_ScannedEntities.empty()) {
                    ImGui::TextDisabled("Click 'Scan Scene' while inside a mission or TacSim.");
                }
                else if (ImGui::BeginTable("SceneMatches", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 140))) {
                    ImGui::TableSetupColumn("Name");
                    ImGui::TableSetupColumn("Interfaces");
                    ImGui::TableSetupColumn("Properties");
                    ImGui::TableHeadersRow();

                    for (const auto& s_M : m_ScannedEntities) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(s_M.m_Name.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextUnformatted(s_M.m_Interfaces.c_str());
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextUnformatted(s_M.m_Properties.c_str());
                    }
                    ImGui::EndTable();
                }
            }

            if (ImGui::CollapsingHeader("Recent Filtered Pin Signals")) {
                std::lock_guard s_Lock(m_DiagMutex);
                if (m_RecentPinEvents.empty()) {
                    ImGui::TextDisabled("No filtered pin events captured yet.");
                }
                else {
                    for (auto it = m_RecentPinEvents.rbegin(); it != m_RecentPinEvents.rend(); ++it) {
                        ImGui::Text("[%s] %s (%s) pin=0x%08X", it->m_TimeText.c_str(), it->m_EntityName.c_str(), it->m_InterfaceHint.c_str(), it->m_PinId);
                    }
                }
            }

            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::PopFont();
    ImGui::End();
    ImGui::PopFont();
}

bool StealthHUD::IsCategoryEnabled(ECollectibleCategory p_Category) const {
    switch (p_Category) {
    case ECollectibleCategory::Card: return m_FilterCards;
    case ECollectibleCategory::Intel: return m_FilterIntel;
    case ECollectibleCategory::Memento: return m_FilterMementos;
    case ECollectibleCategory::Postcard: return m_FilterPostcards;
    case ECollectibleCategory::Legacy: return m_FilterLegacy;
    case ECollectibleCategory::Other:
    default: return m_FilterOther;
    }
}

ZKntCampaignMissionEntity* StealthHUD::FindMissionForCheckpoint(ZKntCheckpointEntity* p_Checkpoint) {
    auto* s_Prog = SDK()->Globals()->KntGameProgressionManager;
    if (!s_Prog || !s_Prog->m_rCurrentCampaignEntity || !p_Checkpoint) {
        return nullptr;
    }

    for (const auto& s_Mission : s_Prog->m_rCurrentCampaignEntity.m_pInterfaceRef->m_missions) {
        if (!s_Mission.m_pInterfaceRef) {
            continue;
        }
        for (const auto& s_Cp : s_Mission.m_pInterfaceRef->m_checkpoints) {
            if (s_Cp.m_pInterfaceRef && s_Cp.m_pInterfaceRef->m_name == p_Checkpoint->m_name) {
                return s_Mission.m_pInterfaceRef;
            }
        }
    }

    return nullptr;
}

std::optional<EKntMissionType> StealthHUD::FindMissionType(ZKntCampaignMissionEntity* p_Mission) {
    if (!p_Mission || !SDK()->Globals()->Missions) {
        return std::nullopt;
    }

    for (const auto& s_MissionData : *SDK()->Globals()->Missions) {
        if (s_MissionData.m_Id == p_Mission->m_missionId) {
            return s_MissionData.m_Type;
        }
    }

    return std::nullopt;
}

StealthHUD::ECollectibleCategory StealthHUD::ClassifyCollectible(
    const std::string& p_Name, const std::string& p_ParentName, const std::string& p_Ifaces, const std::string& p_Props
) {
    const std::string s_All = ToLowerAscii(p_Name + " " + p_ParentName + " " + p_Ifaces + " " + p_Props);

    if (s_All.find("postcard") != std::string::npos) {
        return ECollectibleCategory::Postcard;
    }
    if (s_All.find("playingcard") != std::string::npos || s_All.find("playing_card") != std::string::npos
        || s_All.find("card") != std::string::npos) {
        return ECollectibleCategory::Card;
    }
    if (s_All.find("memento") != std::string::npos || s_All.find("souvenir") != std::string::npos) {
        return ECollectibleCategory::Memento;
    }
    if (s_All.find("legacy") != std::string::npos || s_All.find("relic") != std::string::npos || s_All.find("artifact") != std::string::npos) {
        return ECollectibleCategory::Legacy;
    }
    if (s_All.find("intel") != std::string::npos || s_All.find("dossier") != std::string::npos || s_All.find("mi6file") != std::string::npos) {
        return ECollectibleCategory::Intel;
    }
    return ECollectibleCategory::Other;
}

const char* StealthHUD::CategoryTag(ECollectibleCategory p_Category) {
    switch (p_Category) {
    case ECollectibleCategory::Card: return "CARD";
    case ECollectibleCategory::Intel: return "INTEL";
    case ECollectibleCategory::Memento: return "MEMENTO";
    case ECollectibleCategory::Postcard: return "POSTCARD";
    case ECollectibleCategory::Legacy: return "LEGACY";
    case ECollectibleCategory::Other:
    default: return "COLLECTIBLE";
    }
}

ImVec4 StealthHUD::CategoryColor(ECollectibleCategory p_Category) {
    switch (p_Category) {
    case ECollectibleCategory::Card: return ImVec4(0.96f, 0.78f, 0.30f, 1.0f);     // Gold
    case ECollectibleCategory::Intel: return ImVec4(0.24f, 0.85f, 1.00f, 1.0f);    // MI6 Cyan
    case ECollectibleCategory::Memento: return ImVec4(0.84f, 0.50f, 1.00f, 1.0f);  // Violet
    case ECollectibleCategory::Postcard: return ImVec4(1.00f, 0.56f, 0.30f, 1.0f); // Coral Orange
    case ECollectibleCategory::Legacy: return ImVec4(0.32f, 0.96f, 0.62f, 1.0f);   // Emerald Gold
    case ECollectibleCategory::Other:
    default: return ImVec4(0.95f, 0.92f, 0.72f, 1.0f);                             // Warm Ivory
    }
}

std::string StealthHUD::FormatDuration(double p_Seconds) {
    const int s_Total = std::max(0, static_cast<int>(std::floor(p_Seconds)));
    const int s_Mins = s_Total / 60;
    const int s_Secs = s_Total % 60;
    char s_Buf[32];
    std::snprintf(s_Buf, sizeof(s_Buf), "%02d:%02d", s_Mins, s_Secs);
    return s_Buf;
}

bool StealthHUD::ContainsStealthKeywordCI(const std::string& p_Text) {
    static constexpr std::array<std::string_view, 14> s_Keywords = {
        "challenge", "tacsim", "espionage", "alert", "stealth", "unseen", "danger",
        "gamestat", "bluff", "trespass", "manhunt", "spotted", "combat", "missiontimer"
    };
    const std::string s_Lower = ToLowerAscii(p_Text);
    for (const auto s_Kw : s_Keywords) {
        if (s_Lower.find(s_Kw) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool StealthHUD::IsCollectibleInterface(const std::string& p_Ifaces, bool p_IncludeUnlockables) {
    if (p_Ifaces.empty()) {
        return false;
    }
    if (p_Ifaces.find("ZInteractionUIProvider_Collectible") != std::string::npos
        || p_Ifaces.find("ZCLUnlockCollectible") != std::string::npos
        || p_Ifaces.find("ZCLIsCollectibleUnlocked") != std::string::npos
        || p_Ifaces.find("ZUITriggerCollectibleNotificationEntity") != std::string::npos) {
        return true;
    }
    if (p_IncludeUnlockables && p_Ifaces.find("ZInteractionUIProvider_Unlockable") != std::string::npos) {
        return true;
    }
    return false;
}

DEFINE_PLUGIN_DETOUR(StealthHUD, void, OnClearScene, ZEntitySceneContext* /*th*/, bool /*p_FullyUnloadScene*/) {
    CleanupProbes();
    m_TrackedCollectibles.clear();
    m_TrackedDoors.clear();
    m_NavPathfinder.Clear();
    m_LiveGuidePath = {};
    m_PinnedCollectibleId.store(0, std::memory_order_release);
    m_CollectiblesDirty = true;
    m_NavGraphDirty = true;
    m_InPlayableMission = false;
    m_IsTacSim = false;
    m_IsHub = false;
    m_ModeTag = "IDLE";
    ResetRunState("Scene cleared");
    return {HookAction::Continue()};
}

DEFINE_PLUGIN_DETOUR(
    StealthHUD, void, OnSetCurrentCheckpoint, ZKntGameProgressionManager* th, const TEntityRef<ZKntCheckpointEntity>& p_CheckpointEntity
) {
    p_Hook->CallOriginal(th, p_CheckpointEntity);

    UpdateMissionContext();
    m_NeedsProbeRespawn = true;
    m_CollectiblesDirty = true;
    m_CollectibleRescanCooldownSec = 0.0;
    m_LastLoggedCollectibleCount = static_cast<size_t>(-1);
    m_NavGraphDirty = true;
    m_NavRebuildCooldownSec = 0.0;

    const std::string s_NewCpName = p_CheckpointEntity ? SafeZStringToStd(p_CheckpointEntity.m_pInterfaceRef->m_name) : "";
    if (!m_InPlayableMission && !m_IsHub) {
        m_TrackedCollectibles.clear();
        m_TrackedDoors.clear();
        PublishClearedSnapshot();
    }
    if (m_ResetOnCheckpoint || s_NewCpName != m_LastCheckpointName) {
        ResetRunState("Checkpoint changed/reloaded");
    }
    m_LastCheckpointName = s_NewCpName;

    return {HookAction::Return()};
}

DEFINE_PLUGIN_DETOUR(StealthHUD, void, OnLevelSetStatePlaying, ZLevelManager* /*th*/) {
    UpdateMissionContext();
    m_NeedsProbeRespawn = true;
    m_CollectiblesDirty = true;
    m_CollectibleRescanCooldownSec = 0.0;
    m_LastLoggedCollectibleCount = static_cast<size_t>(-1);
    m_NavGraphDirty = true;
    m_NavRebuildCooldownSec = 0.0;
    return {HookAction::Continue()};
}

DEFINE_PLUGIN_DETOUR(
    StealthHUD, void, OnLoadDynamicBrick, ZEntitySceneContext* /*th*/, const ZRuntimeResourceID& /*p_RuntimeResourceID*/,
    ZEntityRef /*p_EntityRef*/, IEntityFactory* /*p_EntityFactory*/
) {
    m_CollectiblesDirty = true;
    return {HookAction::Continue()};
}

DEFINE_PLUGIN_DETOUR(StealthHUD, void, OnUnloadDynamicBrick, ZEntitySceneContext* /*th*/, const ZRuntimeResourceID& /*p_RuntimeResourceID*/) {
    // Unloaded collectible entities are invalidated automatically on the next 80ms tick via IsValid().
    return {HookAction::Continue()};
}

DEFINE_PLUGIN_DETOUR(StealthHUD, void, OnAddLoadedNavMesh, ZPathfinder* /*th*/, const SPendingLoadedNavMesh& /*p_Pending*/) {
    m_NavGraphDirty = true;
    return {HookAction::Continue()};
}

DEFINE_PLUGIN_DETOUR(StealthHUD, bool, OnRemoveLoadedNavMesh, ZPathfinder* /*th*/, ZPathfinderConfiguration* /*p_Config*/) {
    m_NavGraphDirty = true;
    return {HookAction::Continue()};
}

DEFINE_PLUGIN_DETOUR(StealthHUD, void, OnSignalOutputPin, ZEntityType** p_Entity, uint32_t p_PinId, const ZObjectRef& /*p_Data*/) {
    if (m_LogFilteredPinSignals.load(std::memory_order_acquire) && p_Entity) {
        ZEntityRef s_Ref(p_Entity);
        if (s_Ref) {
            const std::string s_Ifaces = DescribeEntityInterfaces(s_Ref);
            if (ContainsStealthKeywordCI(s_Ifaces) || IsCollectibleInterface(s_Ifaces, true)) {
                ZString s_Name;
                SDK()->GetEntityName(s_Ref, s_Name);

                PinEventRecord s_Rec;
                s_Rec.m_TimeText = FormatDuration(m_RunElapsedSec);
                s_Rec.m_EntityName = s_Name.IsEmpty() ? "(unnamed)" : SafeZStringToStd(s_Name);
                s_Rec.m_InterfaceHint = s_Ifaces;
                s_Rec.m_PinId = p_PinId;

                Logger::Info("[StealthHUD][Pin] [{}] {} ({}) -> OutPin 0x{:08X}", s_Rec.m_TimeText, s_Rec.m_EntityName, s_Rec.m_InterfaceHint, p_PinId);

                std::lock_guard s_Lock(m_DiagMutex);
                m_RecentPinEvents.push_back(std::move(s_Rec));
                if (m_RecentPinEvents.size() > 60) {
                    m_RecentPinEvents.erase(m_RecentPinEvents.begin());
                }
            }
        }
    }

    return {HookAction::Continue()};
}

DEFINE_ZKNT_PLUGIN(StealthHUD)

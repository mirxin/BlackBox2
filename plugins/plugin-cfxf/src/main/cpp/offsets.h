#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace cfxf::collision::offsets {

/** 单一版本（libGame.so build 0x12E0）的字段布局，全部是相对模块基址 / 对象基址的偏移。 */
struct Layout {
    std::size_t buildId = 0;
    std::array<std::uint8_t, 20> expectedBuildId{};

    std::size_t worldVtable = 0;
    std::size_t levelVtable = 0;
    std::size_t bodyVtable = 0;
    std::array<std::size_t, 5> entityVtables{};
    std::size_t namePointer = 0;
    std::size_t worldLevels = 0;
    std::size_t worldDefaultLevel = 0;
    std::size_t levelRootArea = 0;
    std::size_t levelSubAreas = 0;
    std::size_t areaWorld = 0;
    std::size_t areaEntities = 0;
    std::size_t nameMapValue = 0;
    std::size_t entitySetValue = 0;
    std::size_t entityArea = 0;
    std::size_t entityBodies = 0;
    std::size_t entityTransform = 0;
    std::size_t entityCentre = 0;

    std::size_t bodyOwner = 0;
    std::size_t bodyGroup = 0;
    std::size_t bodyOffset = 0;
    std::size_t bodyTrigger = 0;
    std::size_t bodyResources = 0;
    std::size_t bodyMotion = 0;
    std::size_t bodyScale = 0;
    std::size_t bodyShapeGuid = 0;
    std::size_t bodyActor = 0;
    std::size_t bodyPose = 0;
    std::size_t bodyGeneration = 0;

    std::array<std::size_t, 2> resourceVtables{};
    std::size_t implVtable = 0;
    std::size_t holderVtable = 0;
    std::size_t nativeVtable = 0;
    std::size_t resourceReadyOwner = 0;
    std::size_t resourceImpl = 0;
    std::size_t implHolder = 0;
    std::size_t holderNative = 0;
    std::size_t nativeGeometry = 0;
    std::size_t nativePose = 0;

    std::array<std::size_t, 3> triangleMeshVtables{};
    std::size_t geometryScale = 0;
    std::size_t geometryRotation = 0;
    std::size_t geometryMesh = 0;
    std::size_t meshVertexCount = 0;
    std::size_t meshTriangleCount = 0;
    std::size_t meshVertices = 0;
    std::size_t meshIndices = 0;
    std::size_t meshFlags = 0;
    std::size_t meshSmallIndexFlag = 0;
};

[[nodiscard]] const Layout& V55() noexcept;

}

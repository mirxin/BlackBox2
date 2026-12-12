#include "snapshot_text.h"

#include "cfxf/collision_reader.h"
#include "offsets.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <fcntl.h>
#include <string>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace cfxf::bridge {
namespace {

using collision::Address;
using collision::CaptureOptions;
using collision::CaptureResult;
using collision::Matrix4x3;
using collision::MemoryReader;
using collision::Scene;
using collision::Shape;
using collision::Snapshot;
using collision::Source;

constexpr const char* kModuleName = "libGame.so";
constexpr Address kAddressMask = 0x00FFFFFFFFFFFFFFULL;
constexpr std::uint64_t kScanBudgetBytes = 1024ULL * 1024 * 1024;
constexpr std::uint64_t kScanBudgetMs = 4000;
constexpr std::size_t kScanBlockBytes = 64 * 1024;
/** 一次定位失败后多久才重扫：每 2s 重扫一遍整个堆会把游戏拖卡。 */
constexpr std::uint64_t kScanCooldownMs = 5000;
constexpr std::size_t kMaxTextBodies = 40;
constexpr std::size_t kMaxTextShapes = 8;

// ---------------------------------------------------------------- 内存读取

struct Region {
    Address begin = 0;
    Address end = 0;
    std::uint64_t offset = 0;
    bool readable = false;
    bool writable = false;
    std::string path;
};

/**
 * 读取通道统计。宿主的 crc 模块 hook 了 libc 的 process_vm_readv，
 * 所以优先走 raw syscall；raw 也被拦时退回 /proc/self/mem。
 */
struct ReadStats {
    int memFd = -1;
    /** 0 未确定，1 process_vm_readv，2 /proc/self/mem。 */
    int path = 0;
    std::uint64_t vmCalls = 0, vmOk = 0, memCalls = 0, memOk = 0;
};

ReadStats g_reads;

std::size_t VmRead(Address address, void* destination, std::size_t size) noexcept {
    ++g_reads.vmCalls;
    iovec local{};
    iovec remote{};
    local.iov_base = destination;
    local.iov_len = size;
    remote.iov_base = reinterpret_cast<void*>(address);
    remote.iov_len = size;
    const long copied = syscall(__NR_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    if (copied <= 0) return 0;
    ++g_reads.vmOk;
    const auto done = static_cast<std::size_t>(copied);
    return done > size ? size : done;
}

std::size_t ProcMemRead(Address address, void* destination, std::size_t size) noexcept {
    if (g_reads.memFd < 0) {
        const int fd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return 0;
        g_reads.memFd = fd;
    }
    ++g_reads.memCalls;
    const ssize_t copied = pread(g_reads.memFd, destination, size, static_cast<off_t>(address));
    if (copied <= 0) return 0;
    ++g_reads.memOk;
    const auto done = static_cast<std::size_t>(copied);
    return done > size ? size : done;
}

std::size_t ReadSelf(Address address, void* destination, std::size_t size) noexcept {
    if (destination == nullptr || size == 0 || address == 0) return 0;
    if (g_reads.path == 2) return ProcMemRead(address, destination, size);
    if (g_reads.path == 1) {
        if (VmRead(address, destination, size) == size) return size;
        return ProcMemRead(address, destination, size);
    }
    const auto vm = VmRead(address, destination, size);
    if (vm == size) {
        g_reads.path = 1;
        return size;
    }
    const auto mem = ProcMemRead(address, destination, size);
    if (mem == size) {
        g_reads.path = 2;
        return size;
    }
    return vm > mem ? vm : mem;
}

// ---------------------------------------------------------------- maps

std::vector<Region> ReadMaps() {
    std::vector<Region> regions;
    FILE* file = fopen("/proc/self/maps", "r");
    if (file == nullptr) return regions;
    char line[512];
    while (fgets(line, sizeof(line), file) != nullptr) {
        unsigned long long begin = 0, end = 0, offset = 0;
        char perms[8] = {0};
        if (sscanf(line, "%llx-%llx %7s %llx", &begin, &end, perms, &offset) != 4) continue;
        Region region{};
        region.begin = begin;
        region.end = end;
        region.offset = offset;
        region.readable = perms[0] == 'r';
        region.writable = perms[1] == 'w';
        const char* path = std::strchr(line, '/');
        if (path != nullptr) {
            region.path = path;
            while (!region.path.empty() &&
                   (region.path.back() == '\n' || region.path.back() == '\r')) {
                region.path.pop_back();
            }
        }
        regions.push_back(std::move(region));
    }
    fclose(file);
    return regions;
}

/**
 * 模块基址 = 该 so 里 offset 为 0 的那段；找不到再退回第一个同名映射。
 *
 * <p>maps 是地址升序的，通常第一段就是 offset 0，但被加固/重排过时不一定，
 * 只认 offset 0 才不会把基址算错（算错后所有 vtable RVA 都对不上）。</p>
 */
Address FindModuleBase(const std::vector<Region>& regions) {
    Address fallback = 0;
    for (const auto& region : regions) {
        const auto position = region.path.find(kModuleName);
        if (position == std::string::npos) continue;
        if (position != 0 && region.path[position - 1] != '/') continue;
        if (region.offset == 0) return region.begin;
        if (fallback == 0) fallback = region.begin;
    }
    return fallback;
}

/**
 * 地址是否落在可读映射内。
 *
 * <p>maps 按地址升序，用二分找「起点 ≤ address 的最后一段」，比线性扫几千段快得多——
 * 扫描时要按 64KB 块逐次校验，线性版会把时间全花在列表遍历上。</p>
 */
bool Readable(const std::vector<Region>& regions, Address address, std::size_t size) noexcept {
    const auto it = std::upper_bound(
        regions.begin(), regions.end(), address,
        [](Address value, const Region& region) { return value < region.begin; });
    if (it == regions.begin()) return false;
    const Region& region = *(it - 1);
    return address >= region.begin && address < region.end && region.readable &&
           size <= region.end - address;
}

bool MemoryRead(Address address, void* destination, std::size_t size, void* context) noexcept {
    const auto* regions = static_cast<const std::vector<Region>*>(context);
    if (regions == nullptr || !Readable(*regions, address, size)) return false;
    return ReadSelf(address, destination, size) == size;
}

bool ValidPointer(Address address) noexcept {
    return address >= 0x1000 && address <= kAddressMask && address % sizeof(Address) == 0;
}

// ---------------------------------------------------------------- 场景定位

/** 定位过程的全部中间量，失败时直接贴给悬浮窗看。 */
struct ScanInfo {
    Address imageBase = 0;
    Address needle = 0;
    Address world = 0;
    std::size_t regions = 0;
    std::uint64_t moduleBytes = 0, heapBytes = 0, otherBytes = 0;
    std::size_t moduleHits = 0, heapHits = 0, otherHits = 0;
    std::size_t moduleCandidates = 0, heapCandidates = 0, otherCandidates = 0;
    std::size_t levelHits = 0;
    Address firstCandidate = 0;
    std::uint64_t elapsedMs = 0;
    bool budgetExhausted = false;
    bool worldCached = false;
    bool degraded = false;
};

ScanInfo g_scan;

struct SceneCache {
    Address imageBase = 0;
    Address world = 0;
    /** world 只通过了宽松校验（首个 vtable 候选）：先拿来读，过一阵再重扫。 */
    bool degraded = false;
    std::uint64_t nextAttemptMs = 0;
};

std::uint64_t NowMs() noexcept {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

struct SceneFinder {
    MemoryReader memory{};
    const collision::offsets::Layout* layout = nullptr;
    const std::vector<Region>* regions = nullptr;
    SceneCache* cache = nullptr;
    Address imageBase = 0;

    bool Read(Address address, void* destination, std::size_t size) const noexcept {
        return memory.read(address, destination, size, memory.context);
    }

    Address VtableRva(Address pointer) const noexcept {
        const Address address = pointer & kAddressMask;
        return address < imageBase ? 0 : address - imageBase;
    }

    /** 候选的第一个字段是不是 world vtable（宽松校验：只对 vtable，不查子树）。 */
    bool VtableMatch(Address world) const noexcept {
        Address table = 0;
        if (!ValidPointer(world) || !Read(world, &table, sizeof(table))) return false;
        return VtableRva(table) == layout->worldVtable;
    }

    /** 候选 IWorld：vtable 正确，默认等级是合法对象且类型正确。 */
    bool Plausible(Address world) const noexcept {
        if (!ValidPointer(world)) return false;
        Address table = 0, defaultLevel = 0;
        if (!Read(world, &table, sizeof(table))) return false;
        if (VtableRva(table) != layout->worldVtable) return false;
        if (!Read(world + layout->worldDefaultLevel, &defaultLevel, sizeof(defaultLevel))) return false;
        defaultLevel &= kAddressMask;
        if (!ValidPointer(defaultLevel)) return false;
        Address levelTable = 0;
        if (!Read(defaultLevel, &levelTable, sizeof(levelTable))) return false;
        return VtableRva(levelTable) == layout->levelVtable;
    }

    /** 扫描预算：字节数 + 墙钟时间,任一用尽就停。 */
    struct Budget {
        std::uint64_t bytes = kScanBudgetBytes;
        std::uint64_t deadlineMs = 0;
        bool exhausted = false;

        bool Take(std::size_t size) noexcept {
            if (exhausted) return false;
            if (bytes < size || NowMs() >= deadlineMs) {
                exhausted = true;
                return false;
            }
            bytes -= size;
            return true;
        }
    };

    /**
     * 在一个映射里按 8 字节对齐扫 needle（即 world vtable 的绝对地址）。
     *
     * <p>两种命中语义不能混：</p>
     * <ul>
     *   <li>{@code pointerAtHit == false}（模块数据段）：全局变量里存着 world 指针，
     *       命中的**值**才是对象地址；</li>
     *   <li>{@code pointerAtHit == true}（堆）：对象首字段就是 vtable，命中的**地址**即对象起点。</li>
     * </ul>
     */
    Address ScanRegion(const Region& region, Address needle, bool pointerAtHit,
                       std::uint64_t& bytes, std::size_t& hits, std::size_t& candidates,
                       Budget& budget) const {
        std::vector<std::uint8_t> block(kScanBlockBytes);
        Address cursor = (region.begin + 7) & ~static_cast<Address>(7);
        while (cursor + sizeof(Address) <= region.end) {
            const auto chunk = static_cast<std::size_t>(
                std::min<Address>(kScanBlockBytes, region.end - cursor));
            if (!budget.Take(chunk)) return 0;
            bytes += chunk;
            if (Read(cursor, block.data(), chunk)) {
                for (std::size_t offset = 0; offset + sizeof(Address) <= chunk;
                     offset += sizeof(Address)) {
                    Address value = 0;
                    std::memcpy(&value, block.data() + offset, sizeof(value));
                    if (value != needle) continue;
                    ++hits;
                    const Address candidate = pointerAtHit ? cursor + offset : value;
                    if (!ValidPointer(candidate)) continue;
                    ++candidates;
                    // 只把「首字段就是 world vtable」的候选留作降级兜底，
                    // 否则会拿一个完全不相关的地址去读，报的错全是噪声。
                    if (g_scan.firstCandidate == 0 && VtableMatch(candidate))
                        g_scan.firstCandidate = candidate;
                    if (Plausible(candidate)) return candidate;
                }
            }
            cursor += chunk;
        }
        return 0;
    }

    /** 只数命中数，不校验（用于失败时判断「是没命中还是偏移不对」）。 */
    std::size_t CountNeedle(const Region& region, Address needle, Budget& budget) const {
        std::vector<std::uint8_t> block(kScanBlockBytes);
        std::size_t hits = 0;
        Address cursor = (region.begin + 7) & ~static_cast<Address>(7);
        while (cursor + sizeof(Address) <= region.end) {
            const auto chunk = static_cast<std::size_t>(
                std::min<Address>(kScanBlockBytes, region.end - cursor));
            if (!budget.Take(chunk)) return hits;
            if (Read(cursor, block.data(), chunk)) {
                for (std::size_t offset = 0; offset + sizeof(Address) <= chunk;
                     offset += sizeof(Address)) {
                    Address value = 0;
                    std::memcpy(&value, block.data() + offset, sizeof(value));
                    if (value == needle) ++hits;
                }
            }
            cursor += chunk;
        }
        return hits;
    }

    bool ModuleRegion(const Region& region) const {
        const auto position = region.path.find(kModuleName);
        return position != std::string::npos;
    }

    bool HeapRegion(const Region& region) const {
        if (!region.writable || !region.readable) return false;
        // 匿名映射：没有路径，或者 Android 的 [anon:...] / [heap] 标签。
        return region.path.empty() || region.path.front() == '[';
    }

    /**
     * 多轮定位 world。
     *
     * <p>顺序按「命中概率 × 扫描代价」排：模块数据段最小、匿名堆最可能装对象，
     * 最后才是其他带路径/只读映射。预算按墙钟 4s 截断，超时就带着已扫统计返回失败，
     * 由 Cooldown 决定什么时候再试。</p>
     */
    Address Locate() {
        g_scan = ScanInfo{};
        g_scan.imageBase = imageBase;
        g_scan.needle = imageBase + layout->worldVtable;
        g_scan.regions = regions->size();

        Budget budget{};
        budget.deadlineMs = NowMs() + kScanBudgetMs;
        const auto started = NowMs();

        // 第一轮：libGame.so 自己的可读段。
        for (const auto& region : *regions) {
            if (!region.readable || !ModuleRegion(region)) continue;
            const Address hit = ScanRegion(region, g_scan.needle, false, g_scan.moduleBytes,
                                           g_scan.moduleHits, g_scan.moduleCandidates, budget);
            if (hit != 0) return Found(hit);
        }
        // 第二轮：匿名可写映射，对象最常躺在这里。
        for (const auto& region : *regions) {
            if (!HeapRegion(region)) continue;
            const Address hit = ScanRegion(region, g_scan.needle, true, g_scan.heapBytes,
                                           g_scan.heapHits, g_scan.heapCandidates, budget);
            if (hit != 0) return Found(hit);
        }
        // 第三轮：带路径的其他可写映射（ashmem、别的 so 的数据段堆）。
        for (const auto& region : *regions) {
            if (!region.readable || !region.writable || HeapRegion(region) || ModuleRegion(region))
                continue;
            const Address hit = ScanRegion(region, g_scan.needle, true, g_scan.otherBytes,
                                           g_scan.otherHits, g_scan.otherCandidates, budget);
            if (hit != 0) return Found(hit);
        }
        // 第四轮：剩余可读映射（只读段里通常是指针数组，命中的值才是对象）。
        for (const auto& region : *regions) {
            if (!region.readable || region.writable || ModuleRegion(region)) continue;
            const Address hit = ScanRegion(region, g_scan.needle, false, g_scan.otherBytes,
                                           g_scan.otherHits, g_scan.otherCandidates, budget);
            if (hit != 0) return Found(hit);
        }
        g_scan.budgetExhausted = budget.exhausted;

        // 定位失败时数一下 level vtable 命中数：有命中说明基址与偏移可信，
        // 只是 world 指针不在我们扫到的映射里；一个都没有则更像基址/偏移不对。
        Budget counter{};
        counter.bytes = 32ULL * 1024 * 1024;
        counter.deadlineMs = NowMs() + 1500;
        const Address levelNeedle = imageBase + layout->levelVtable;
        for (const auto& region : *regions) {
            if (!region.readable) continue;
            g_scan.levelHits += CountNeedle(region, levelNeedle, counter);
            if (counter.exhausted || g_scan.levelHits > 4096) break;
        }
        g_scan.elapsedMs = NowMs() - started;

        // 一个通过严格校验的都没有，但确实扫到过 vtable 指针：把第一个候选当 world 交出去，
        // 让读取器继续往下走 —— 它报的错（哪一级偏移不对）比「场景不可用」有用得多。
        if (g_scan.firstCandidate != 0) {
            g_scan.degraded = true;
            return Found(g_scan.firstCandidate);
        }
        return 0;
    }

    Address Found(Address world) {
        g_scan.world = world;
        return world;
    }
};

bool ResolveScene(void* context, Scene& scene) noexcept {
    auto* finder = static_cast<SceneFinder*>(context);
    if (finder == nullptr || finder->imageBase == 0) return false;
    SceneCache& cache = *finder->cache;
    if (cache.imageBase != finder->imageBase) {
        // so 被重新加载：旧地址全部作废。
        cache = SceneCache{};
        cache.imageBase = finder->imageBase;
    }

    const auto accept = [&](Address world, bool degraded) {
        cache.world = world;
        cache.degraded = degraded;
        g_scan.world = world;
        g_scan.degraded = degraded;
        scene.imageBase = cache.imageBase;
        scene.world = world;
        scene.generation = world;
        return true;
    };

    if (cache.world != 0) {
        if (finder->Plausible(cache.world)) {
            g_scan = ScanInfo{};
            g_scan.imageBase = finder->imageBase;
            g_scan.needle = finder->imageBase + finder->layout->worldVtable;
            g_scan.regions = finder->regions->size();
            g_scan.world = cache.world;
            g_scan.worldCached = true;
            return accept(cache.world, false);
        }
        if (cache.degraded && NowMs() < cache.nextAttemptMs) {
            // 降级地址还在冷却期：继续用它，让读取器报出具体断点。
            return accept(cache.world, true);
        }
    }

    if (NowMs() < cache.nextAttemptMs) return false;

    const Address world = finder->Locate();
    if (world == 0) {
        cache.world = 0;
        cache.degraded = false;
        cache.nextAttemptMs = NowMs() + kScanCooldownMs;
        return false;
    }
    if (g_scan.degraded) cache.nextAttemptMs = NowMs() + kScanCooldownMs;
    return accept(world, g_scan.degraded);
}

// ---------------------------------------------------------------- 文本

std::string Format(const char* format, ...) __attribute__((format(printf, 1, 2)));

std::string Format(const char* format, ...) {
    char buffer[512];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    return std::string(buffer);
}

std::string Hex(Address value) {
    return Format("%llX", static_cast<unsigned long long>(value));
}

std::string Matrix(const Matrix4x3& matrix) {
    return Format("%.1f %.1f %.1f / %.1f %.1f %.1f / %.1f %.1f %.1f / %.1f %.1f %.1f",
                  matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5],
                  matrix[6], matrix[7], matrix[8], matrix[9], matrix[10], matrix[11]);
}

template <std::size_t N>
std::string Components(const std::array<float, N>& values) {
    std::string text;
    for (std::size_t i = 0; i < N; ++i) {
        if (i != 0) text += ", ";
        text += Format("%.3f", values[i]);
    }
    return text;
}

std::string Position(const Matrix4x3& matrix) {
    return Format("%.2f, %.2f, %.2f", matrix[3], matrix[7], matrix[11]);
}

std::string GuidText(const std::array<std::uint8_t, 16>& guid) {
    return Format("%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                  guid[0], guid[1], guid[2], guid[3], guid[4], guid[5], guid[6], guid[7],
                  guid[8], guid[9], guid[10], guid[11], guid[12], guid[13], guid[14], guid[15]);
}

std::string ShapeLabel(const Shape& shape) {
    if (!shape.type) return std::string(collision::Name(shape.status));
    return std::string(collision::Name(*shape.type));
}

void AppendShape(std::string& text, const Shape& shape, std::size_t index) {
    text += Format("    [%zu] %s  %s / %s\n", index, ShapeLabel(shape).c_str(),
                   collision::Name(shape.status), collision::Name(shape.stage));
    text += Format("        资源 %s\n", Hex(shape.resource).c_str());
    if (shape.impl != 0 || shape.holder != 0 || shape.native != 0) {
        text += Format("        链路 impl %s  holder %s  native %s\n",
                       Hex(shape.impl).c_str(), Hex(shape.holder).c_str(),
                       Hex(shape.native).c_str());
    }
    if (shape.geometry != 0) text += Format("        几何 %s\n", Hex(shape.geometry).c_str());
    if (shape.localPose) {
        text += Format("        局部旋转 %s  位移 %s\n",
                       Components(shape.localPose->rotationXyzw).c_str(),
                       Components(shape.localPose->translation).c_str());
    }
    if (shape.primitive) {
        const auto& primitive = *shape.primitive;
        text += Format("        尺寸 %u 维  %.3f, %.3f, %.3f\n", primitive.dimensionCount,
                       primitive.dimensions[0], primitive.dimensions[1], primitive.dimensions[2]);
    }
    if (shape.meshScale) {
        text += Format("        网格缩放 %s  旋转 %s\n",
                       Components(shape.meshScale->scaleXyz).c_str(),
                       Components(shape.meshScale->rotationXyzw).c_str());
    }
    if (shape.triangleMesh) {
        const auto& mesh = *shape.triangleMesh;
        text += Format("        网格 #%zu  源 %s  %zu 顶点 / %zu 三角形  索引 %u 字节  flags %02X\n",
                       mesh.id, Hex(mesh.source).c_str(), mesh.vertices.size(),
                       mesh.indices.size() / 3, static_cast<unsigned>(mesh.sourceIndexBytes),
                       static_cast<unsigned>(mesh.flags));
        text += Format("        包围盒 %.2f, %.2f, %.2f ~ %.2f, %.2f, %.2f\n",
                       mesh.bounds[0], mesh.bounds[1], mesh.bounds[2],
                       mesh.bounds[3], mesh.bounds[4], mesh.bounds[5]);
    }
}

void AppendBody(std::string& text, const collision::RigidBody& body, std::size_t index) {
    const char* entityName = body.entityName.empty() ? "<未命名>" : body.entityName.c_str();
    const char* levelName = body.levelName.empty() ? "<未命名>" : body.levelName.c_str();
    text += Format("#%zu  %s  @ %s%s\n", index, entityName, levelName,
                   body.defaultLevel ? "（默认等级）" : "");
    text += Format("    刚体 %s  实体 %s  区域 %s  等级 %s\n",
                   Hex(body.component).c_str(), Hex(body.entity).c_str(),
                   Hex(body.area).c_str(), Hex(body.level).c_str());
    text += Format("    序号 %zu   generation %u   actor %s\n",
                   body.indexInEntity, body.generation, Hex(body.actor).c_str());
    text += Format("    位置 %s\n", Position(body.bodyPose).c_str());
    text += Format("    centre %d, %d, %d   scale %s\n", body.centre[0], body.centre[1],
                   body.centre[2], Components(body.scale).c_str());
    text += Format("    group %08X   motion %u   trigger %u   采样 %llu ms\n", body.group,
                   static_cast<unsigned>(body.motion), static_cast<unsigned>(body.trigger),
                   static_cast<unsigned long long>(body.sampledAtMilliseconds));
    text += Format("    guid %s\n", GuidText(body.shapeGuid).c_str());
    text += Format("    entityTransform %s\n", Matrix(body.entityTransform).c_str());
    text += Format("    bodyOffset      %s\n", Matrix(body.bodyOffset).c_str());
    text += Format("    bodyPose        %s\n", Matrix(body.bodyPose).c_str());

    if (body.shapes.empty()) {
        text += "    形状 无\n";
        return;
    }
    text += Format("    形状 %zu 个\n", body.shapes.size());
    std::size_t shown = 0;
    for (const auto& shape : body.shapes) {
        if (shown >= kMaxTextShapes) break;
        AppendShape(text, shape, shown);
        ++shown;
    }
    if (body.shapes.size() > shown)
        text += Format("    ... 另有 %zu 个形状未列出\n", body.shapes.size() - shown);
}

std::string ReadPathName() {
    switch (g_reads.path) {
        case 1: return "process_vm_readv";
        case 2: return "/proc/self/mem";
        default: return "未确定";
    }
}

/** 把一段内存按 8 字节一组打印成十六进制，用来人工比对是不是 vtable 只差几字节。 */
std::string DumpWords(std::vector<Region>& regions, Address address, std::size_t words) {
    if (!ValidPointer(address)) return "（地址无效）";
    std::string text;
    for (std::size_t i = 0; i < words; ++i) {
        Address value = 0;
        if (!MemoryRead(address + i * sizeof(Address), &value, sizeof(value), &regions))
            return text + Format("+%02zX 读不到\n", i * sizeof(Address));
        text += Format("+%02zX %s\n", i * sizeof(Address), Hex(value).c_str());
    }
    return text;
}

/**
 * 基址自检：libGame.so 里 0x12E0 处应有 20 字节构建指纹。
 *
 * <p>这是整套偏移的唯一锚点——指纹不对，说明基址算错或版本不匹配，
 * 那么后面所有 vtable 扫描都是白扫。失败时先把这一条摆在最前面。</p>
 */
bool BuildIdMatches(std::vector<Region>& regions) {
    const auto& layout = collision::offsets::V55();
    std::array<std::uint8_t, 20> actual{};
    if (!MemoryRead(g_scan.imageBase + layout.buildId, actual.data(), actual.size(), &regions))
        return false;
    return actual == layout.expectedBuildId;
}

std::string DescribeBuildId(std::vector<Region>& regions) {
    const auto& layout = collision::offsets::V55();
    std::array<std::uint8_t, 20> actual{};
    const Address base = g_scan.imageBase;
    if (!MemoryRead(base + layout.buildId, actual.data(), actual.size(), &regions))
        return Format("构建指纹    读不到 %s + %zX（基址可疑）\n", Hex(base).c_str(),
                      static_cast<std::size_t>(layout.buildId));
    if (actual == layout.expectedBuildId)
        return Format("构建指纹    匹配 %s + %zX\n", Hex(base).c_str(),
                      static_cast<std::size_t>(layout.buildId));
    std::string actualText;
    for (const auto byte : actual) actualText += Format("%02X", byte);
    return Format("构建指纹    不匹配 %s + %zX 实际 %s\n", Hex(base).c_str(),
                  static_cast<std::size_t>(layout.buildId), actualText.c_str());
}

/** 失败时把定位过程的所有中间量摊开，便于判断是「没命中」还是「偏移不对」。 */
std::string RenderFailure(const CaptureResult& result, std::vector<Region>& regions) {
    std::string text;
    text += Format("状态     %s\n", collision::Name(result.status));
    if (result.detail != nullptr && *result.detail != '\0')
        text += Format("原因     %s\n", result.detail);
    if (result.address != 0)
        text += Format("出错地址 %s\n", Hex(result.address).c_str());
    text += "\n";
    text += Format("libGame基址 %s\n", Hex(g_scan.imageBase).c_str());
    text += DescribeBuildId(regions);
    text += Format("期望vtable  %s（world 对象开头应是这个值）\n", Hex(g_scan.needle).c_str());
    text += Format("映射总数    %zu 段\n", g_scan.regions);
    text += Format("模块扫描    %.2f MB   命中 %zu   通过校验 %zu\n",
                   static_cast<double>(g_scan.moduleBytes) / (1024.0 * 1024.0),
                   g_scan.moduleHits, g_scan.moduleCandidates);
    text += Format("堆扫描      %.2f MB   命中 %zu   通过校验 %zu\n",
                   static_cast<double>(g_scan.heapBytes) / (1024.0 * 1024.0),
                   g_scan.heapHits, g_scan.heapCandidates);
    text += Format("其他扫描    %.2f MB   命中 %zu   通过校验 %zu\n",
                   static_cast<double>(g_scan.otherBytes) / (1024.0 * 1024.0),
                   g_scan.otherHits, g_scan.otherCandidates);
    if (g_scan.degraded)
        text += Format("降级读取    用首个候选 %s 继续，下面的报错就是链条断点\n",
                       Hex(g_scan.firstCandidate).c_str());
    else if (g_scan.firstCandidate != 0)
        text += Format("首个候选    %s（未通过校验）\n", Hex(g_scan.firstCandidate).c_str());
    text += Format("level命中   %zu%s\n", g_scan.levelHits,
                   g_scan.levelHits > 0
                       ? "（基址与偏移可信，只是没找到 world）"
                       : "（基址或偏移可能不对）");
    if (g_scan.elapsedMs != 0) {
        text += Format("扫描耗时    %llu ms   扫描 %.1f MB\n",
                       static_cast<unsigned long long>(g_scan.elapsedMs),
                       static_cast<double>(g_scan.moduleBytes + g_scan.heapBytes +
                                           g_scan.otherBytes) / (1024.0 * 1024.0));
    }
    if (g_scan.budgetExhausted)
        text += Format("扫描预算用尽（%llu ms 上限），可能还有未扫到的映射\n",
                       static_cast<unsigned long long>(kScanBudgetMs));
    text += Format("读取通道    %s   vm %llu/%llu   mem %llu/%llu\n", ReadPathName().c_str(),
                   static_cast<unsigned long long>(g_reads.vmOk),
                   static_cast<unsigned long long>(g_reads.vmCalls),
                   static_cast<unsigned long long>(g_reads.memOk),
                   static_cast<unsigned long long>(g_reads.memCalls));

    // world 候选的开头 8 个指针：正常情况下第 0 个就是期望的 vtable 地址。
    const Address dump = result.address != 0 ? result.address
                        : (g_scan.world != 0 ? g_scan.world : g_scan.firstCandidate);
    if (dump != 0) {
        text += Format("\n候选 %s 的前 64 字节：\n", Hex(dump).c_str());
        text += DumpWords(regions, dump, 8);
    }
    return text;
}

std::string Render(const Snapshot& snapshot, std::size_t maxBodies) {
    std::string text;
    text += Format("读取 %llu ms   刚体 %zu   地图定位 %s%s\n",
                   static_cast<unsigned long long>(snapshot.captureMilliseconds),
                   snapshot.bodies.size(), g_scan.worldCached ? "缓存" : "本轮扫描",
                   g_scan.degraded ? "（降级）" : "");
    text += Format("world   %s\n", Hex(snapshot.scene.world).c_str());
    text += Format("libGame %s\n", Hex(snapshot.scene.imageBase).c_str());
    text += Format("等级 %zu   区域 %zu   实体 %zu\n", snapshot.levels, snapshot.areas,
                   snapshot.entities);
    const auto& mesh = snapshot.meshStatistics;
    text += Format("网格 %zu 个（复用 %zu）  %.1f MB   顶点 %llu   三角形 %llu\n",
                   mesh.uniqueMeshes, mesh.cacheHits,
                   static_cast<double>(mesh.storageBytes) / (1024.0 * 1024.0),
                   static_cast<unsigned long long>(mesh.totalVertices),
                   static_cast<unsigned long long>(mesh.totalTriangles));
    text += Format("读取通道 %s   vm %llu/%llu   mem %llu/%llu   扫描 %.1f MB\n",
                   ReadPathName().c_str(),
                   static_cast<unsigned long long>(g_reads.vmOk),
                   static_cast<unsigned long long>(g_reads.vmCalls),
                   static_cast<unsigned long long>(g_reads.memOk),
                   static_cast<unsigned long long>(g_reads.memCalls),
                   static_cast<double>(g_scan.moduleBytes + g_scan.heapBytes +
                                       g_scan.otherBytes) / (1024.0 * 1024.0));
    if (snapshot.bodies.empty()) {
        text += "\n世界里没有刚体（可能还没进对局，或刚体在非默认等级里）\n";
        return text;
    }
    text += '\n';

    const auto shown = std::min(maxBodies, snapshot.bodies.size());
    for (std::size_t i = 0; i < shown; ++i) AppendBody(text, snapshot.bodies[i], i);
    if (snapshot.bodies.size() > shown)
        text += Format("... 另有 %zu 个刚体未列出\n", snapshot.bodies.size() - shown);
    return text;
}

std::string CaptureAndRender(std::size_t maxBodies) {
    auto regions = ReadMaps();
    if (regions.empty()) return "无法读取 /proc/self/maps";

    const Address imageBase = FindModuleBase(regions);
    if (imageBase == 0) return std::string("未找到 ") + kModuleName + "（不是在游戏进程里）";
    // 只刷新基址相关字段，保留上一轮 Locate 的统计（冷却中的失败要显示它）。
    g_scan.imageBase = imageBase;
    g_scan.needle = imageBase + collision::offsets::V55().worldVtable;
    g_scan.regions = regions.size();
    g_scan.worldCached = false;

    // 先验基址再扫堆：基址错时扫满 4 秒毫无意义，这里直接告诉开发者是哪一步不对。
    if (!BuildIdMatches(regions)) {
        std::string expected;
        for (const auto byte : collision::offsets::V55().expectedBuildId)
            expected += Format("%02X", byte);
        return "libGame.so 构建指纹不匹配：偏移表（V55）对应的不是当前游戏版本。\n\n" +
               Format("libGame基址 %s\n", Hex(imageBase).c_str()) +
               Format("指纹位置    +0x%zX\n", static_cast<std::size_t>(collision::offsets::V55().buildId)) +
               DescribeBuildId(regions) +
               Format("期望指纹    %s\n", expected.c_str()) +
               "\n请确认游戏版本与 offsets.cpp 里的 V55 是否一致。\n";
    }

    static SceneCache cache;
    SceneFinder finder{};
    finder.memory.read = &MemoryRead;
    finder.memory.context = &regions;
    finder.layout = &collision::offsets::V55();
    finder.regions = &regions;
    finder.cache = &cache;
    finder.imageBase = imageBase;

    Source source{};
    source.memory = finder.memory;
    source.resolveScene = &ResolveScene;
    source.sceneContext = &finder;

    CaptureOptions options{};
    options.maxMilliseconds = 5000;
    options.maxBodies = std::min<std::size_t>(maxBodies == 0 ? 256 : maxBodies, 4096);
    options.readTriangleMeshes = true;

    Snapshot snapshot{};
    const auto result = collision::Capture(source, snapshot, options);
    if (!result) return RenderFailure(result, regions);
    return Render(snapshot, std::min(kMaxTextBodies, options.maxBodies));
}

}

char* CaptureText(int maxBodies) noexcept {
    std::string text;
    try {
        text = CaptureAndRender(maxBodies <= 0 ? 0 : static_cast<std::size_t>(maxBodies));
    } catch (...) {
        return nullptr;
    }
    auto* buffer = static_cast<char*>(std::malloc(text.size() + 1));
    if (buffer == nullptr) return nullptr;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return buffer;
}

void FreeText(char* text) noexcept {
    std::free(text);
}

}

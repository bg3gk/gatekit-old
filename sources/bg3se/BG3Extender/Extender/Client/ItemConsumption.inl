#include <Extender/Client/ItemConsumption.h>
#include <atomic>
#include <cmath>
#include <mutex>

BEGIN_NS(ecl::consumption)

// Only the fields observed in the input record are named. The pointer belongs to
// the engine and is valid inside the constructor call; never retain it or the VM.
struct LogEntity
{
    uint32_t Kind;
    uint32_t Padding;
    uint64_t Id;
    std::byte Other[24];
};
struct LogEntry
{
    double Timestamp;
    LogEntity Actor;
    LogEntity Item;
};
static_assert(offsetof(LogEntry, Actor) + offsetof(LogEntity, Id) == 0x10);
static_assert(offsetof(LogEntry, Item) + offsetof(LogEntity, Id) == 0x38);

using Constructor = void* (void*, LogEntry const*);
static Constructor* original{};
static bool installed{};
static std::atomic_uint64_t lastListener{};
static std::atomic_uint64_t generation{};
static std::atomic_bool pending{};
static std::mutex queueMutex;
static Batch queue;
static std::array<Entry, 512> recent{};
static size_t recentCount{}, recentCursor{};

static void Capture(LogEntry const& record, uint64_t listener, uint64_t epoch)
{
    if (record.Actor.Kind != 1 || record.Item.Kind != 2
        || record.Actor.Id == NetId::Unassigned || record.Item.Id == NetId::Unassigned
        || !std::isfinite(record.Timestamp)) return;
    std::lock_guard lock(queueMutex);
    if (!lastListener.load() || generation.load() != epoch) return;
    Entry entry{record.Timestamp, record.Actor.Id, record.Item.Id, listener};
    for (size_t i = 0; i < recentCount; ++i) {
        auto const& seen = recent[i];
        if (seen.Timestamp == entry.Timestamp && seen.Actor == entry.Actor && seen.Item == entry.Item) return;
    }
    if (queue.Count == queue.Entries.size()) {
        ++queue.Dropped;
        return;
    }
    recent[recentCursor] = entry;
    recentCursor = (recentCursor + 1) % recent.size();
    recentCount = (std::min)(recentCount + 1, recent.size());
    queue.Entries[queue.Count++] = entry;
    pending.store(true);
}

static void* Observe(void* self, LogEntry const* record)
{
    auto epoch = generation.load();
    auto listener = lastListener.load();
    if (listener && record) Capture(*record, listener, epoch);
    return original(self, record);
}

void Initialize()
{
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"bg3_dx11.exe"));
    if (!base || installed) return;
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER const*>(base);
    auto pe = reinterpret_cast<IMAGE_NT_HEADERS64 const*>(base + dos->e_lfanew);
    if (pe->FileHeader.TimeDateStamp != 0x6ab1357d || pe->OptionalHeader.SizeOfImage != 0x65b5000) return;
    // registry signature bg3_dx11.exe+0x14CC8B0 --limit 160 (unique at 84 bytes).
    // Negative entries cover relocations. Future binaries require independent verification.
    static constexpr int16_t signature[] = {
        0x48,0x89,0x4c,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,
        0x8b,0xec,0x48,0x83,0xec,0x30,0x4c,0x8b,0xf2,0x48,0x8b,0xf9,0x45,0x33,0xe4,0x44,
        0x89,0x65,0x48,0xf2,0x0f,0x10,0x0a,0xe8,-1,-1,-1,-1,0x90,0x48,0x8d,0x05,
        -1,-1,-1,-1,0x48,0x89,0x07,0x48,0x8d,0x05,-1,-1,-1,-1,0x48,0x89,0x47,0x10,
        0x48,0x8d,0x4f,0x68,0x49,0x8d,0x56,0x08,0xe8,-1,-1,-1,-1,0x90,0x41,0x8b,0x5e,0x5c
    };
    static_assert(std::size(signature) == 84);
    auto target = base + 0x14cc8b0;
    for (size_t i = 0; i < std::size(signature); ++i)
        if (signature[i] >= 0 && signature[i] != target[i]) return;
    original = reinterpret_cast<Constructor*>(target);
    if (DetourTransactionBegin() != NO_ERROR) return;
    if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR
        || DetourAttach(reinterpret_cast<PVOID*>(&original), reinterpret_cast<PVOID>(&Observe)) != NO_ERROR) {
        DetourTransactionAbort();
        return;
    }
    installed = DetourTransactionCommit() == NO_ERROR;
}

void Shutdown()
{
    Clear();
    if (!installed || DetourTransactionBegin() != NO_ERROR) return;
    if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR
        || DetourDetach(reinterpret_cast<PVOID*>(&original), reinterpret_cast<PVOID>(&Observe)) != NO_ERROR) {
        DetourTransactionAbort();
        return;
    }
    if (DetourTransactionCommit() == NO_ERROR) installed = false;
}

bool Available() { return installed; }
bool HasEntries() { return pending.load(); }
void ListenThrough(uint64_t listener) { lastListener.store(listener); }

void Clear()
{
    lastListener.store(0);
    std::lock_guard lock(queueMutex);
    generation.fetch_add(1);
    recentCount = recentCursor = queue.Count = queue.Dropped = 0;
    pending.store(false);
}

void Drain(Batch& batch)
{
    std::lock_guard lock(queueMutex);
    std::copy_n(queue.Entries.begin(), queue.Count, batch.Entries.begin());
    batch.Count = queue.Count;
    batch.Dropped = queue.Dropped;
    queue.Count = queue.Dropped = 0;
    pending.store(false);
}

END_NS()

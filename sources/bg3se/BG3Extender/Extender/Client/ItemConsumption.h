#pragma once
#include <array>

BEGIN_NS(ecl::consumption)

struct Entry
{
    double Timestamp;
    uint64_t Actor;
    uint64_t Item;
    uint64_t LastListener;
};

struct Batch
{
    std::array<Entry, 256> Entries{};
    size_t Count{};
    size_t Dropped{};
};

void Initialize();
void Shutdown();
bool Available();
void ListenThrough(uint64_t listener);
void Clear();
bool HasEntries();
void Drain(Batch& batch);

END_NS()

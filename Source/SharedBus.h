#pragma once
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

// Строки с кириллицей: исходники в UTF-8
#define RU(s) juce::String::fromUTF8 (s)

namespace ceq
{
constexpr int numBands = 64;     // полос в спектре (20 Гц ... 20 кГц, лог. шкала)
constexpr int maxSlots = 16;     // максимум одновременных экземпляров
constexpr float floorDb = -120.0f;

// центр/граница полосы: index = 0..numBands
inline float bandFreq (float index)
{
    return 20.0f * std::pow (1000.0f, index / (float) numBands);
}

struct Slot
{
    std::atomic<juce::uint32> owner;      // 0 = слот свободен
    std::atomic<juce::int64> heartbeat;   // время последнего обновления, мс
    std::atomic<int> group;               // группа (0..3)
    char name[32];                        // имя канала, UTF-8
    float bands[numBands];                // уровни по полосам, дБ
};

struct Block
{
    Slot slots[maxSlots];
};

struct Peer
{
    juce::String name;
    int slot = -1;
    std::array<float, numBands> bands {};
};

// Один файл в папке temp, отображённый в память. Им пользуются все
// экземпляры плагина (и в одном процессе, и в разных).
class SharedBus
{
public:
    SharedBus()
    {
        auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getChildFile ("ConflictEQ_bus_v1.bin");

        juce::InterProcessLock lock ("ConflictEQ_bus_lock");
        juce::InterProcessLock::ScopedLockType sl (lock);

        if (file.getSize() != (juce::int64) sizeof (Block))
        {
            file.deleteFile();
            if (auto os = file.createOutputStream())
            {
                std::vector<char> zeros (sizeof (Block), 0);
                os->write (zeros.data(), zeros.size());
                os->flush();
            }
        }

        map = std::make_unique<juce::MemoryMappedFile> (file, juce::MemoryMappedFile::readWrite, false);

        if (map->getData() != nullptr && map->getSize() >= sizeof (Block))
            block = static_cast<Block*> (map->getData());
    }

    bool isValid() const { return block != nullptr; }

    int claimSlot (juce::uint32 id)
    {
        if (block == nullptr)
            return -1;

        juce::InterProcessLock lock ("ConflictEQ_bus_lock");
        juce::InterProcessLock::ScopedLockType sl (lock);

        const auto now = juce::Time::currentTimeMillis();

        for (int i = 0; i < maxSlots; ++i)
        {
            auto& s = block->slots[i];
            if (s.owner.load() == 0 || now - s.heartbeat.load() > 3000)
            {
                s.owner = id;
                s.heartbeat = now;
                return i;
            }
        }
        return -1;
    }

    bool ownedBy (int slot, juce::uint32 id) const
    {
        return block != nullptr && slot >= 0 && block->slots[slot].owner.load() == id;
    }

    void release (int slot, juce::uint32 id)
    {
        if (ownedBy (slot, id))
        {
            block->slots[slot].heartbeat = 0;
            block->slots[slot].owner = 0;
        }
    }

    void publish (int slot, const juce::String& name, int group, const std::array<float, numBands>& bands)
    {
        if (block == nullptr || slot < 0)
            return;

        auto& s = block->slots[slot];
        name.copyToUTF8 (s.name, sizeof (s.name));
        s.group = group;
        std::copy (bands.begin(), bands.end(), s.bands);
        s.heartbeat = juce::Time::currentTimeMillis();
    }

    std::vector<Peer> getPeers (int mySlot, int group) const
    {
        std::vector<Peer> out;
        if (block == nullptr)
            return out;

        const auto now = juce::Time::currentTimeMillis();

        for (int i = 0; i < maxSlots; ++i)
        {
            if (i == mySlot)
                continue;

            auto& s = block->slots[i];
            if (s.owner.load() == 0 || now - s.heartbeat.load() > 1500 || s.group.load() != group)
                continue;

            Peer p;
            p.slot = i;
            p.name = juce::String::fromUTF8 (s.name, (int) sizeof (s.name));
            std::copy (s.bands, s.bands + numBands, p.bands.begin());
            out.push_back (std::move (p));
        }
        return out;
    }

private:
    std::unique_ptr<juce::MemoryMappedFile> map;
    Block* block = nullptr;
};
} // namespace ceq

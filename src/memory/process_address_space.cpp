#include <memory/process_address_space.h>
#include <memory/criticalsection.h>
using namespace gtos::memory;
namespace {
    const uint32_t Present = 1, Writable = 2, User = 4;
    const uint64_t Accessed = 0x20, Dirty = 0x40;
    const uint32_t CacheDisabled = 0x10;
    const uint32_t AddressMask = 0xFFFFF000u;
    const uint64_t KernelPdeMask = AddressMask | Present | Writable | Accessed;
    const uint64_t KernelPteMask = AddressMask | Present | Writable | 0x18 | Accessed | Dirty | 0x200;
    const uint64_t PhysicalMask = 0x000FFFFFFFFFF000ULL;
    const uint64_t AddressLimit = 0x100000000ULL;
    // BSP interrupt guards serialize successful reservations across all owners.
    // This sequence deliberately survives Destroy() and process slot reuse.
    uint32_t nextRegionHandle = 1;
    // Ephemeral full-check workspace, not authoritative ownership. Every caller
    // holds the BSP interrupt guard; kernel mapping queries do not reenter Layout.
    const uint32_t DefaultIndexSlots = 8192;
    uint32_t defaultLayoutAddresses[DefaultIndexSlots], defaultLayoutFrames[DefaultIndexSlots];
    static_assert(ProcessAddressSpace::MaximumCapacityPages < DefaultIndexSlots, "bounded layout index load");
    uint32_t IndexSlots(uint32_t capacity) {
        if (capacity <= ProcessAddressSpace::MaximumCapacityPages) return DefaultIndexSlots;
        uint32_t slots = DefaultIndexSlots;
        while (slots < 2 * capacity) slots *= 2;
        return slots;
    }
    // Rebuild both ownership indexes on every complete audit. Group the
    // stores so large images do not pay one loop branch per empty slot.
    void ClearIndex(uint32_t* entries, uint32_t count) {
        while (count >= 8) {
            entries[0] = entries[1] = entries[2] = entries[3] = 0;
            entries[4] = entries[5] = entries[6] = entries[7] = 0;
            entries += 8;
            count -= 8;
        }
        while (count) entries[--count] = 0;
    }
    uint32_t LayoutHash(uint32_t number, uint32_t slots) {
        const uint32_t hash = number * 2654435761U;
        return (hash ^ (hash >> 16)) & (slots - 1);
    }
    // Only sort scratch indices. Slots must stay stable, including after a
    // release and reuse. A heap bounds the work even for descending hints.
    template<typename Key>
    void SortRegionSlots(uint32_t* order, uint32_t count, Key key) {
        const auto sift = [=](uint32_t root, uint32_t end) {
            const uint32_t item = order[root], value = key(item);
            while (root < end / 2) {
                uint32_t child = 2 * root + 1;
                if (child + 1 < end && key(order[child]) < key(order[child + 1])) ++child;
                if (value >= key(order[child])) break;
                order[root] = order[child];
                root = child;
            }
            order[root] = item;
        };
        for (uint32_t i = count / 2; i; --i) sift(i - 1, count);
        for (uint32_t end = count; end > 1; ) {
            const uint32_t largest = order[0];
            order[0] = order[--end];
            order[end] = largest;
            sift(0, end);
        }
    }
#ifdef GTOS_PROCESS_MEMORY_TEST
    // The host harness substitutes hardware registers only, never mapping policy.
    extern "C" uint32_t gtos_process_memory_test_cr0, gtos_process_memory_test_cr3;
    extern "C" uint32_t gtos_process_memory_test_cr4;
    extern "C" bool gtos_process_memory_test_bsp;
    extern "C" void gtos_process_memory_test_invalidate(uint32_t address);
#endif
    uint32_t CurrentDirectory() {
#ifdef GTOS_PROCESS_MEMORY_TEST
        return gtos_process_memory_test_cr3 & AddressMask;
#else
        uint32_t value; asm volatile("movl %%cr3,%0" : "=r"(value));
        return value & AddressMask;
#endif
    }
    bool SafeHardware(bool pae) {
#ifdef GTOS_PROCESS_MEMORY_TEST
        return gtos_process_memory_test_bsp
            && (gtos_process_memory_test_cr0 & 0x80010000u) == 0x80010000u
            && ((gtos_process_memory_test_cr4 & (1u << 5)) != 0) == pae;
#else
        uint32_t cr0, cr4;
        asm volatile("movl %%cr0,%0; movl %%cr4,%1" : "=r"(cr0), "=r"(cr4));
        if ((cr0 & 0x80010000u) != 0x80010000u || ((cr4 & (1u << 5)) != 0) != pae)
            return false;
        uint32_t before, after;
        asm volatile("pushfl; popl %0; movl %0,%1; xorl $0x200000,%1;"
                     "pushl %1; popfl; pushfl; popl %1; pushl %0; popfl"
                     : "=&r"(before), "=&r"(after) : : "cc", "memory");
        if (!((before ^ after) & 0x200000)) return false;
        uint32_t a, b, c, d;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
        if (a < 1) return false;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        // No APs can be started by GTOS without APIC+MSR support. Refuse such
        // CPUs anyway rather than claiming that a caller's BSP identity is known.
        if ((d & ((1u << 5) | (1u << 9))) != ((1u << 5) | (1u << 9))) return false;
        uint32_t low, high;
        asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x1B));
        return (low & (1u << 8)) != 0; // IA32_APIC_BASE.BSP, not an APIC-ID guess.
#endif
    }
    bool UserPage(uint32_t address) {
        return !(address & 4095) && address >= ProcessAddressSpace::UserBase
            && address < ProcessAddressSpace::UserLimit;
    }
    void ClearPages(uint32_t address, uint32_t count) {
        volatile uint32_t* words = (volatile uint32_t*)address;
        // Eight aligned stores per iteration without using a task's FP state.
        for (uint32_t blocks = count * (4096 / (8 * sizeof(uint32_t))); blocks; --blocks, words += 8) {
            words[0] = 0;
            words[1] = 0;
            words[2] = 0;
            words[3] = 0;
            words[4] = 0;
            words[5] = 0;
            words[6] = 0;
            words[7] = 0;
        }
    }
    void ClearPage(uint32_t address) { ClearPages(address, 1); }
    void CopyCheckedBytes(uint8_t* destination, const uint8_t* source, uint32_t length) {
        if (length >= 512) {
            // The checked ranges are disjoint. Copy whole words within this
            // mapped span, then any remaining bytes.
            uint32_t words = length / sizeof(uint32_t);
            asm volatile("cld; rep movsl" : "+D"(destination), "+S"(source), "+c"(words)
                         : : "memory", "cc");
            length %= sizeof(uint32_t);
        }
        for (uint32_t i = 0; i < length; ++i) destination[i] = source[i];
    }
    uint64_t FrameAddress(uint32_t number) { return (uint64_t)number << 12; }
    bool HighFrame(uint32_t number) { return number >= (AddressLimit >> 12); }
    uint64_t PageEntry(uint32_t number, bool writable) {
        return FrameAddress(number) | Present | User | (writable ? Writable : 0);
    }
}
ProcessAddressSpace::ProcessAddressSpace() : kernel(0), frames(0), imageSource(0),
    imageBorrowers(0), directory(0),
    kernelDirectory(0), pageCount(0), remoteExecutions(0), pages(inlinePages), pageLimit(MaximumPages),
    metadataBase(0), metadataPages(0), dynamicLimit(DynamicLimit),
    regions(inlineRegions), regionLimit(MaximumRegions), pendingPageCount(0), pendingTableCount(0),
    prepared(false), sealed(false), contentLayout(LayoutUnchecked), layoutSlots(0),
    linearImagePages(0), denseLayoutAddresses(false), frameIndexRanges{}, error(ProcessMemoryOk) {
    for (uint32_t& frame : directories) frame = 0;
    for (uint32_t& frame : tables) frame = 0;
    for (uint32_t i = 0; i < MaximumPages; ++i) {
        pages[i] = {};
        inlinePendingPages[i] = {};
    }
    for (uint32_t i = 0; i < MaximumRegions; ++i)
        inlineRegions[i] = {};
    for (PendingTable& table : inlinePendingTables) table = {};
}
bool ProcessAddressSpace::Fail(ProcessMemoryError value) const { error = value; return false; }
bool ProcessAddressSpace::Context(bool allowOwnDirectory) const {
    if (!SafeHardware(kernel->pae)) return Fail(ProcessMemoryUnsafeContext);
    const uint32_t active = CurrentDirectory();
    if (directory && active == directory && !allowOwnDirectory) return Fail(ProcessMemoryActive);
    if (active != kernelDirectory && !(allowOwnDirectory && directory && active == directory))
        return Fail(ProcessMemoryUnsafeContext);
    return true;
}
inline bool ProcessAddressSpace::KernelPageAlias(uint32_t page, bool writable) const {
    const uint64_t mask = PhysicalMask | Present | User | CacheDisabled | (writable ? Writable : 0);
    const uint32_t expected = page | Present | (writable ? Writable : 0);
    return page && (kernel->leafLocked(page) & mask) == expected;
}
bool ProcessAddressSpace::KernelAlias(uint32_t address, uint32_t length, bool writable) const {
    uint32_t page = address >> 12;
    if (!page || !length || length > AddressLimit - address || !kernel->directory) return false;
    const uint32_t end = ((address + (length - 1)) >> 12) + 1;
    const uint32_t shift = kernel->pae ? 9 : 10;
    const uint32_t width = 1U << shift;
    const uint32_t flags = Present | (writable ? Writable : 0);
    const uint32_t lowMask = AddressMask | flags | User | CacheDisabled;
    constexpr uint32_t highMask = PhysicalMask >> 32;
    // A consecutive run may cross a page table. Fetch the table once per span
    // and still check the physical address and protection of every entry.
    while (page < end) {
        const uint32_t table = kernel->tables[page >> shift];
        if (!table) return false;
        const uint32_t firstLeaf = page & (width - 1);
        const uint32_t tableEnd = page + width - firstLeaf;
        const uint32_t stop = end < tableEnd ? end : tableEnd;
        uint32_t mismatch = 0;
        if (kernel->pae) {
            const uint64_t* entries = reinterpret_cast<const uint64_t*>(table) + firstLeaf;
            // Four consecutive identity aliases share the same flag masks.
            // Check both words of every PAE entry, including high address bits.
            for (; stop - page >= 4; page += 4, entries += 4) {
                const uint32_t expected = (page << 12) | flags;
                mismatch |= expected ^ ((uint32_t)entries[0] & lowMask);
                mismatch |= (expected + 4096) ^ ((uint32_t)entries[1] & lowMask);
                mismatch |= (expected + 8192) ^ ((uint32_t)entries[2] & lowMask);
                mismatch |= (expected + 12288) ^ ((uint32_t)entries[3] & lowMask);
                const uint64_t any = entries[0] | entries[1] | entries[2] | entries[3];
                mismatch |= (uint32_t)(any >> 32) & highMask;
            }
            for (; page < stop; ++page, ++entries) {
                const uint64_t entry = *entries;
                mismatch |= ((page << 12) | flags) ^ ((uint32_t)entry & lowMask);
                mismatch |= (uint32_t)(entry >> 32) & highMask;
            }
        } else {
            const uint32_t* entries = reinterpret_cast<const uint32_t*>(table) + firstLeaf;
            for (; page < stop; ++page, ++entries)
                mismatch |= ((page << 12) | flags) ^ (*entries & lowMask);
        }
        if (mismatch) return false;
    }
    return true;
}
uint64_t ProcessAddressSpace::DirectoryEntry(uint32_t index, bool shared) const {
    if (kernel->pae) {
        const uint32_t* levels = shared ? kernel->directories : directories;
        return kernel->entry(levels[index / 512], index % 512);
    }
    return kernel->entry(shared ? kernelDirectory : directory, index);
}
void ProcessAddressSpace::WriteDirectoryEntry(uint32_t index, uint64_t value) {
    if (kernel->pae) kernel->writeEntry(directories[index / 512], index % 512, value);
    else kernel->writeEntry(directory, index, value);
}
void ProcessAddressSpace::SetTable(uint32_t index, uint32_t frame) {
    tables[index - kernel->directoryIndex(UserBase)] = frame;
    WriteDirectoryEntry(index, frame ? frame | Present | Writable | User : 0);
}
void ProcessAddressSpace::WriteLeaf(uint32_t address, uint64_t value) {
    kernel->writeEntry(OwnTable(kernel->directoryIndex(address)), kernel->leafIndex(address), value);
}
bool ProcessAddressSpace::ValidPaeRoot(const PhysicalMemoryManager& allocator, uint32_t root,
                                       const uint32_t* levels) const {
    if (!kernel->pae) return true;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t page = levels[i];
        // TCG sets the accessed bit in 32-bit PAE PDPTEs. Keep every
        // other flag and the complete physical address under validation.
        if (!page || page == root || !allocator.isAllocatedLocked(page) || !KernelPageAlias(page, true)
            || (kernel->entry(root, i) & ~Accessed) != (page | Present)) return false;
        for (uint32_t previous = 0; previous < i; ++previous)
            if (levels[previous] == page) return false;
    }
    return true;
}
bool ProcessAddressSpace::AllocateRoot() {
    if (!AllocateFrame(directory)) return false;
    if (kernel->pae) {
        for (uint32_t i = 0; i < 4; ++i) {
            if (!AllocateFrame(directories[i])) {
                FreeRoot();
                return false;
            }
            kernel->writeEntry(directory, i, directories[i] | Present);
        }
    }
    // CR3 and the four PAE root entries stay fixed for the lifetime of this space.
    for (uint32_t i = 0; i < DirectoryCount(); ++i)
        WriteDirectoryEntry(i, DirectoryEntry(i, true));
    return true;
}
void ProcessAddressSpace::FreeRoot() {
    ClearPage(directory); frames->free(directory); directory = 0;
    for (uint32_t& page : directories)
        if (page) { ClearPage(page); frames->free(page); page = 0; }
}
bool ProcessAddressSpace::AllocateFrame(uint32_t& address) {
    address = 0;
    if (!frames->allocate(address)) return Fail(ProcessMemoryNoMemory);
    if (!KernelPageAlias(address, true)) {
        frames->free(address); address = 0;
        return Fail(ProcessMemoryBadAlias);
    }
    ClearPage(address);
    return true;
}
bool ProcessAddressSpace::AllocateDataFrame(uint32_t& number) {
    uint64_t high;
    // Page tables, loaded images and shared/DMA pages still use low RAM.
    if (kernel->highWindow && frames->allocateHigh(high)) {
        number = (uint32_t)(high >> 12);
        ClearDataFrame(number);
        return true;
    }
    uint32_t low;
    if (!AllocateFrame(low)) return false;
    number = low >> 12;
    return true;
}
inline bool ProcessAddressSpace::ValidDataFrame(uint32_t number) const {
    if (HighFrame(number))
        return kernel->highWindow && frames->isHighAllocatedIndexLocked(number - (uint32_t)(AddressLimit >> 12));
    const uint32_t address = number << 12;
    return frames->isAllocatedLocked(address) && !IsMetadataFrame(address) && KernelPageAlias(address, true);
}
bool ProcessAddressSpace::ValidDataFrameRun(uint32_t first, uint32_t count) const {
    if (HighFrame(first))
        return kernel->highWindow && frames->isAllocatedRunLocked(first - (uint32_t)(AddressLimit >> 12),
                                                                  count, true);
    if (!frames->isAllocatedRunLocked(first, count, false)) return false;
    const uint32_t address = first << 12;
    const uint32_t bytes = count * 4096;
    if (metadataBase && address < (uint64_t)metadataBase + metadataPages * 4096
        && (uint64_t)address + bytes > metadataBase) return false;
    return KernelAlias(address, bytes, true);
}
uint32_t ProcessAddressSpace::MapDataFrame(uint32_t number) const {
    if (!HighFrame(number)) return number << 12;
    kernel->bindHighWindow(FrameAddress(number));
    return kernel->highWindow;
}
void ProcessAddressSpace::UnmapDataFrame(uint32_t number) const {
    if (HighFrame(number)) kernel->bindHighWindow(0);
}
void ProcessAddressSpace::ClearDataFrame(uint32_t number) const {
    ClearPage(MapDataFrame(number));
    UnmapDataFrame(number);
}
void ProcessAddressSpace::FreeDataFrame(uint32_t number) {
    ClearDataFrame(number);
    if (HighFrame(number)) frames->freeHigh(FrameAddress(number));
    else frames->free(number << 12);
}
bool ProcessAddressSpace::Prepare(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator) {
    return Prepare(sharedKernel, allocator, MaximumPages);
}
bool ProcessAddressSpace::Prepare(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                                  uint32_t capacityPages) {
    return Prepare(sharedKernel, allocator, capacityPages, DynamicLimit);
}
bool ProcessAddressSpace::Prepare(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                                  uint32_t capacityPages, uint32_t dynamicEnd) {
    return PrepareWithLimit(sharedKernel, allocator, capacityPages, dynamicEnd,
                            MaximumCapacityPages, MaximumRegions);
}
bool ProcessAddressSpace::PrepareContent(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                                         uint32_t capacityPages, uint32_t dynamicEnd) {
    return PrepareWithLimit(sharedKernel, allocator, capacityPages, dynamicEnd,
                            MaximumContentCapacityPages, MaximumContentRegions);
}
bool ProcessAddressSpace::PrepareContentFile(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                                             uint32_t capacityPages, uint32_t dynamicEnd) {
    return PrepareWithLimit(sharedKernel, allocator, capacityPages, dynamicEnd,
                            MaximumContentFileCapacityPages, MaximumContentRegions);
}
uint32_t ProcessAddressSpace::PageMetadataBytes(uint32_t capacityPages) {
    uint32_t bytes = capacityPages * sizeof(Page);
    if (capacityPages > MaximumCapacityPages) bytes += 2 * IndexSlots(capacityPages) * sizeof(uint32_t);
    return bytes;
}
uint32_t ProcessAddressSpace::MetadataFrameCount(uint32_t capacityPages, uint32_t maximumRegions) const {
    uint32_t bytes = PageMetadataBytes(capacityPages);
    if (maximumRegions > MaximumRegions) {
        const uint32_t pages = ContentCommitCapacity(capacityPages);
        // Include the initial partial page table for an unaligned interval.
        const uint32_t tables = 1 + (pages + LeafCount() - 2) / LeafCount();
        bytes += maximumRegions * sizeof(Region) + pages * sizeof(PendingPage)
            + tables * sizeof(PendingTable);
    }
    return (bytes + 4095) / 4096;
}
uint32_t ProcessAddressSpace::ContentCommitCapacity(uint32_t capacityPages) {
    return capacityPages < MaximumContentCommitPages ? capacityPages : MaximumContentCommitPages;
}
ProcessAddressSpace::PendingPage* ProcessAddressSpace::PendingPages() {
    return regionLimit == MaximumRegions ? inlinePendingPages
        : reinterpret_cast<PendingPage*>(regions + regionLimit);
}
ProcessAddressSpace::PendingTable* ProcessAddressSpace::PendingTables() {
    return regionLimit == MaximumRegions ? inlinePendingTables
        : reinterpret_cast<PendingTable*>(PendingPages() + ContentCommitCapacity(pageLimit));
}
bool ProcessAddressSpace::IsMetadataFrame(uint32_t address) const {
    return metadataBase && address >= metadataBase && address - metadataBase < metadataPages * 4096;
}
uint32_t* ProcessAddressSpace::LayoutIndex(bool byFrame) const {
    if (pageLimit <= MaximumCapacityPages) return byFrame ? defaultLayoutFrames : defaultLayoutAddresses;
    uint32_t* addresses = (uint32_t*)(metadataBase + pageLimit * sizeof(Page));
    return byFrame ? addresses + IndexSlots(pageLimit) : addresses;
}
bool ProcessAddressSpace::PrepareWithLimit(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                                           uint32_t capacityPages, uint32_t dynamicEnd,
                                           uint32_t maximumPages, uint32_t maximumRegions) {
    InterruptGuard guard;
    if (prepared || directory || frames) return Fail(ProcessMemoryBadState);
    if (capacityPages < MaximumPages || capacityPages > maximumPages)
        return Fail(ProcessMemoryLimit);
    if ((dynamicEnd & 4095) || dynamicEnd <= DynamicBase || dynamicEnd > DynamicLimit)
        return Fail(ProcessMemoryBadRange);
    const PagingStatistics state = sharedKernel.getStatistics();
    if (!state.prepared || !state.enabled || !state.sealedForSharing
        || !sharedKernel.usesAllocator(allocator) || !allocator.getStatistics().initialized)
        return Fail(ProcessMemoryBadState);
    if (!SafeHardware(sharedKernel.pae) || CurrentDirectory() != state.directoryAddress)
        return Fail(ProcessMemoryUnsafeContext);
    kernel = &sharedKernel; kernelDirectory = state.directoryAddress;
    // The shared mapper is trusted, but its raw structures must satisfy the
    // supervisor-only contract before borrowing any directory entry.
    bool valid = allocator.isAllocatedLocked(kernelDirectory)
        && KernelPageAlias(kernelDirectory, true)
        && KernelAlias((uint32_t)this, sizeof(*this), true)
        && KernelAlias((uint32_t)&allocator, sizeof(allocator), true)
        && KernelAlias((uint32_t)&sharedKernel, sizeof(sharedKernel), true)
        && ValidPaeRoot(allocator, kernelDirectory, sharedKernel.directories)
        && sharedKernel.highDevicesIntact();
    for (uint32_t di = 0; valid && di < DirectoryCount(); ++di) {
        const uint64_t pde = DirectoryEntry(di, true);
        // Validate the actual walk against the tables used to check shared mappings.
        if ((pde & AddressMask) != sharedKernel.tables[di]) { valid = false; break; }
        if (!pde) continue;
        if (!(pde & Present) || (pde & ~KernelPdeMask) || !(pde & Writable) || UserDirectory(di)) {
            valid = false; break;
        }
        const uint32_t table = pde & AddressMask;
        if (!table || table == kernelDirectory || !allocator.isAllocatedLocked(table)
            || !KernelPageAlias(table, true)) { valid = false; break; }
        for (uint32_t page : sharedKernel.directories)
            if (page == table) valid = false;
        for (uint32_t previous = 0; previous < di; ++previous)
            if ((DirectoryEntry(previous, true) & AddressMask) == table) valid = false;
        for (uint32_t ti = 0; valid && ti < LeafCount(); ++ti) {
            const uint64_t pte = kernel->entry(table, ti);
            if (pte && (!(pte & Present) || (pte & ~KernelPteMask))) {
                const uint32_t address = (di * LeafCount() + ti) << 12;
                valid = sharedKernel.matchesHighDevice(address, pte);
            }
        }
    }
    if (!valid) {
        kernel = 0; kernelDirectory = 0;
        return Fail(ProcessMemoryBadTemplate);
    }
    frames = &allocator;
    if (capacityPages > MaximumPages || maximumRegions > MaximumRegions) {
        const uint32_t count = MetadataFrameCount(capacityPages, maximumRegions);
        uint32_t base = 0;
        if (!frames->allocateContiguous(count, base)) {
            frames = 0; kernel = 0; kernelDirectory = 0;
            return Fail(ProcessMemoryNoMemory);
        }
        if (!KernelAlias(base, count * 4096, true)) {
            frames->freeContiguous(base, count);
            frames = 0; kernel = 0; kernelDirectory = 0;
            return Fail(ProcessMemoryBadAlias);
        }
        for (uint32_t i = 0; i < count; ++i) ClearPage(base + i * 4096);
        metadataBase = base; metadataPages = count;
        pages = (Page*)base; pageLimit = capacityPages;
    } else {
        // The inline case has to establish the ownership array itself. Prepare already writes dynamicLimit, because it cannot
        // assume the constructor ran: a freestanding harness enters with zeroed storage, and MetadataLayout then rejects the
        // space it just built because pageLimit is zero and pages does not point at the inline array.
        pages = inlinePages; pageLimit = capacityPages;
    }
    if (!AllocateRoot()) {
        if (metadataBase) {
            frames->freeContiguous(metadataBase, metadataPages);
            metadataBase = metadataPages = 0; pages = inlinePages; pageLimit = MaximumPages;
        }
        frames = 0; kernel = 0; kernelDirectory = 0;
        return false;
    }
    regionLimit = maximumRegions;
    // Keep the browser's extra reservations in its own supervisor metadata.
    regions = regionLimit == MaximumRegions ? inlineRegions
        : (Region*)(metadataBase + PageMetadataBytes(pageLimit));
    dynamicLimit = dynamicEnd; prepared = true; contentLayout = LayoutUnchecked; layoutSlots = 0;
    error = ProcessMemoryOk;
    return true;
}
int ProcessAddressSpace::IndexedLayoutPage(uint32_t key, bool byFrame) const {
    const uint32_t* entries = LayoutIndex(byFrame);
    const uint32_t slots = layoutSlots;
    if (!slots) return -1;
    if (!byFrame && denseLayoutAddresses) {
        if (!UserPage(key)) return -1;
        const uint32_t index = (key - UserBase) >> 12;
        if (index < linearImagePages)
            return index < pageCount && pages[index].address == key ? (int)index : -1;
        const uint32_t directory = kernel->directoryIndex(key) - kernel->directoryIndex(UserBase);
        const uint32_t offset = entries[directory], leaf = kernel->leafIndex(key);
        if (!offset || offset >= slots || leaf >= slots - offset) return -1;
        const uint32_t record = entries[offset + leaf];
        if (!record || record > pageCount || pages[record - 1].address != key) return -1;
        return (int)(record - 1);
    }
    if (byFrame && (frameIndexRanges[0].count || frameIndexRanges[1].count)) {
        const bool high = HighFrame(key);
        const FrameIndexRange& range = frameIndexRanges[high];
        const uint32_t offset = key - range.first;
        if (offset >= range.count) return -1;
        const uint32_t record = entries[offset + (high ? frameIndexRanges[0].count : 0)];
        if (!record || record > pageCount || pages[record - 1].frameNumber != key) return -1;
        return (int)(record - 1);
    }
    uint32_t slot = LayoutHash(byFrame ? key : key >> 12, slots);
    for (uint32_t count = 0; count < slots; ++count) {
        const uint32_t record = entries[slot];
        if (!record || record > pageCount) return -1;
        const Page& page = pages[record - 1];
        if ((byFrame ? page.frameNumber : page.address) == key) return (int)(record - 1);
        slot = (slot + 1) & (slots - 1);
    }
    return -1;
}
int ProcessAddressSpace::FindRegion(uint32_t handle) const {
    if (!handle || handle > 0x7FFFFFFFu) return -1;
    for (uint32_t i = 0; i < regionLimit; ++i)
        if (regions[i].handle == handle) return (int)i;
    return -1;
}
int ProcessAddressSpace::PageRegion(const Page& page) const {
    // The slot locates the reservation; the full handle still proves identity.
    if (!page.region || page.regionSlot >= regionLimit
        || regions[page.regionSlot].handle != page.region) return -1;
    return page.regionSlot;
}
bool ProcessAddressSpace::SharesFrame(const Page& page) const {
    const int index = PageRegion(page);
    return index >= 0 && regions[index].sharedFrames;
}
bool ProcessAddressSpace::MetadataLayout() const {
    if (pageLimit < MaximumPages || pageLimit > MaximumContentFileCapacityPages) return false;
    if (regionLimit == MaximumRegions) {
        if (regions != inlineRegions) return false;
    } else if (regionLimit != MaximumContentRegions || !metadataBase ||
               regions != (Region*)(metadataBase + PageMetadataBytes(pageLimit))) {
        return false;
    }
    if (!metadataBase)
        return pages == inlinePages && !metadataPages && pageLimit == MaximumPages;
    if (pages != (Page*)metadataBase || (metadataBase & 4095)
        || (pageLimit == MaximumPages && regionLimit == MaximumRegions)
        || metadataPages != MetadataFrameCount(pageLimit, regionLimit)
        || metadataPages * 4096 > AddressLimit - metadataBase
        || !KernelAlias(metadataBase, metadataPages * 4096, true)) return false;
    if (IsMetadataFrame(directory) || IsMetadataFrame(kernelDirectory)) return false;
    if (!frames->isAllocatedRunLocked(metadataBase >> 12, metadataPages, false)) return false;
    for (uint32_t i = 0; i < 4; ++i)
        if (IsMetadataFrame(directories[i]) || IsMetadataFrame(kernel->directories[i])) return false;
    // Owned tables cover only the user arena. Shared entries cover the
    // whole address space, one directory at a time under PAE.
    const uint32_t userTables = (UserLimit - UserBase) >> (kernel->pae ? 21 : 22);
    for (uint32_t i = 0; i < userTables; ++i)
        if (IsMetadataFrame(tables[i])) return false;
    const uint32_t stride = kernel->pae ? 2 : 1;
    const uint32_t levels = kernel->pae ? 4 : 1;
    for (uint32_t i = 0; i < levels; ++i) {
        const uint32_t* words = (const uint32_t*)(kernel->pae ? kernel->directories[i] : kernelDirectory);
        for (uint32_t word = 0; word < 1024; word += stride)
            if (IsMetadataFrame(words[word] & AddressMask)) return false;
    }
    return true;
}
bool ProcessAddressSpace::LayoutRoot() const {
    const PagingStatistics state = kernel->getStatistics();
    if (!state.prepared || !state.enabled || !state.sealedForSharing
        || state.directoryAddress != kernelDirectory
        || (kernel->highWindow && kernel->leafLocked(kernel->highWindow)))
        return Fail(ProcessMemoryBadTemplate);
    if (!frames->isAllocatedLocked(directory) || !KernelPageAlias(directory, true)
        || !KernelPageAlias(kernelDirectory, true)) return Fail(ProcessMemoryBadAlias);
    if (!ValidPaeRoot(*frames, kernelDirectory, kernel->directories)) return Fail(ProcessMemoryBadTemplate);
    if (!ValidPaeRoot(*frames, directory, directories)) return Fail(ProcessMemoryBadMapping);
    return true;
}
bool ProcessAddressSpace::LayoutDirectories(LeafAudit* audit) const {
    // LayoutRoot has checked the supervisor aliases (and all four PAE roots).
    // Audit the contiguous shared spans separately from the user tables.
    // Copies need the full audit even when their ownership index is cached.
    const uint32_t firstUser = kernel->directoryIndex(UserBase);
    const uint32_t endUser = kernel->directoryIndex(UserLimit - 1) + 1;
    const bool pae = kernel->pae;
    const uint32_t stride = pae ? 2 : 1;
    const auto check = [&](uint32_t sharedDirectory, uint32_t ownedDirectory,
                           uint32_t first, uint32_t count) {
        const uint32_t* sharedEntries = (const uint32_t*)sharedDirectory;
        const uint32_t* ownEntries = (const uint32_t*)ownedDirectory;
        const auto inDirectory = [&](uint32_t index) {
            if (index <= first) return 0u;
            return index - first < count ? index - first : count;
        };
        const auto sharedMatches = [&](uint32_t begin, uint32_t end) {
            uint32_t mismatch = 0;
            for (uint32_t word = begin * stride; word < end * stride; word += stride) {
                const uint32_t shared = sharedEntries[word], own = ownEntries[word];
                const uint32_t sharedHigh = pae ? sharedEntries[word + 1] : 0;
                if (pae) mismatch |= ownEntries[word + 1] ^ sharedHigh;
                mismatch |= (shared ^ own) & ~(uint32_t)Accessed;
                // A wholly absent shared entry must also be wholly absent
                // in the process. Accessed alone is not a valid entry.
                if (!(shared | sharedHigh)) mismatch |= own;
            }
            return !mismatch;
        };
        const uint32_t begin = inDirectory(firstUser), end = inDirectory(endUser);
        if (!sharedMatches(0, begin)) return Fail(ProcessMemoryBadMapping);
        for (uint32_t i = begin; i < end; ++i) {
            const uint32_t word = i * stride;
            const uint32_t index = first + i - firstUser;
            const uint32_t table = tables[index];
            if (sharedEntries[word] || (pae && sharedEntries[word + 1]))
                return Fail(table ? ProcessMemoryBadMapping : ProcessMemoryBadTemplate);
            const uint32_t own = ownEntries[word];
            if (pae && ownEntries[word + 1]) return Fail(ProcessMemoryBadMapping);
            if (!table) {
                if (own) return Fail(ProcessMemoryBadMapping);
                continue;
            }
            if (!frames->isAllocatedLocked(table) || !KernelPageAlias(table, true)
                || (own & ~Accessed) != (table | Present | Writable | User))
                return Fail(ProcessMemoryBadMapping);
            if (audit) audit->pending[index / 32] |= 1U << (index % 32);
        }
        return sharedMatches(end, count) || Fail(ProcessMemoryBadMapping);
    };
    if (!pae) return check(kernelDirectory, directory, 0, 1024);
    for (uint32_t i = 0; i < 4; ++i) {
        if (!check(kernel->directories[i], directories[i], i * 512, 512)) return false;
    }
    return true;
}
bool ProcessAddressSpace::CheckLeafCount(uint32_t expected, const LeafAudit& audit) const {
    uint32_t nonzero = 0;
    uint32_t first = 0;
    for (uint32_t word : audit.pending) {
        while (word) {
            const uint32_t* leaves = (const uint32_t*)tables[first + __builtin_ctz(word)];
            uint32_t used = 0;
            if (kernel->pae) {
                for (uint32_t ti = 0; ti < 512; ++ti)
                    used += (leaves[2 * ti] | leaves[2 * ti + 1]) != 0;
            } else {
                for (uint32_t ti = 0; ti < 1024; ++ti)
                    used += leaves[ti] != 0;
            }
            nonzero += used;
            word &= word - 1;
        }
        first += 32;
    }
    // Exact, distinct live mappings account for every present page. Any
    // extra nonzero entry, including one without Present, must be refused.
    return nonzero == expected || Fail(ProcessMemoryBadMapping);
}
bool ProcessAddressSpace::LinearImageTable(uint32_t first, uint32_t table) const {
    // The record number itself indexes this table. Check every record and
    // both halves of each live leaf. AuditFrames still proves ownership.
    const uint32_t* entries = reinterpret_cast<const uint32_t*>(table);
    const Page* records = pages + first;
    const uint32_t base = UserBase + first * 4096;
    const uint32_t hardwareBits = (uint32_t)(Accessed | Dirty);
    const bool borrowed = records[0].borrowedImage;
    if (borrowed && !imageSource) return false;
    uint32_t difference = 0;
    for (uint32_t i = 0; i < 512; ++i) {
        const Page& page = records[i];
        difference |= (page.address ^ (base + i * 4096)) | page.region | page.regionSlot;
        difference |= !page.present | page.writable | (page.borrowedImage != borrowed);
        difference |= (page.frameNumber >> 20) | entries[2 * i + 1];
        difference |= (entries[2 * i] & ~hardwareBits) ^ (uint32_t)PageEntry(page.frameNumber, false);
    }
    return !difference;
}
bool ProcessAddressSpace::PrepareLayoutAddressIndex(uint32_t slots, LeafAudit* audit) const {
    uint32_t* const entries = LayoutIndex(false);
    denseLayoutAddresses = false;
    linearImagePages = 0;
    if (pageLimit > MaximumCapacityPages && pageCount) {
        const uint32_t shift = kernel->pae ? 21 : 22;
        const uint32_t directories = (UserLimit - UserBase) >> shift;
        const uint32_t leaves = 1U << (shift - 12);
        uint32_t end = directories;
        // The prefix maps each audited user table to its range of index slots.
        // If the tables are too sparse to fit, reuse the array as a hash index.
        for (uint32_t i = 0; i < directories; ++i) {
            entries[i] = 0;
            if (!tables[i]) continue;
            if (leaves > slots - end) { end = 0; break; }
            entries[i] = end;
            end += leaves;
        }
        if (end) {
            // Only the initial run can stay in place when removing dynamic
            // pages swaps the last record into a hole. A zero directory slot
            // rejects any later record claiming an address in this run.
            if (audit && kernel->pae) {
                const uint32_t imageLimit = (DynamicBase - UserBase) >> 12;
                while (linearImagePages < imageLimit && pageCount - linearImagePages >= 512) {
                    const uint32_t table = linearImagePages >> 9;
                    if (!entries[table] || !LinearImageTable(linearImagePages, tables[table])) break;
                    audit->pending[table / 32] &= ~(1U << (table % 32));
                    entries[table] = 0;
                    linearImagePages += 512;
                }
            }
            const uint32_t start = directories + linearImagePages;
            ClearIndex(entries + start, end - start);
            // The leaf audit below fills these slots as it validates each page.
            denseLayoutAddresses = true;
            return true;
        }
    }
    ClearIndex(entries, slots);
    for (uint32_t i = 0; i < pageCount; ++i) {
        const uint32_t address = pages[i].address;
        uint32_t slot = LayoutHash(address >> 12, slots), count = 0;
        while (entries[slot]) {
            if (pages[entries[slot] - 1].address == address || ++count == slots)
                return Fail(ProcessMemoryBadMapping);
            slot = (slot + 1) & (slots - 1);
        }
        entries[slot] = i + 1;
    }
    return true;
}
ProcessAddressSpace::FrameAudit* (*ProcessAddressSpace::startFrameAudit)(const ProcessAddressSpace&) = nullptr;
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
static uint32_t completedFrameAudits;
extern "C" uint32_t GtosCompletedFrameAudits() {
    return __atomic_load_n(&completedFrameAudits, __ATOMIC_RELAXED);
}
#endif
bool ProcessAddressSpace::FrameAudit::PendingWork() const {
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == Pending;
}
void ProcessAddressSpace::FrameAudit::Run() {
    uint32_t expected = Pending;
    if (!__atomic_compare_exchange_n(&state, &expected, Running, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
    const bool valid = space->AuditFrames();
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
    __atomic_fetch_add(&completedFrameAudits, 1U, __ATOMIC_RELAXED);
#endif
    __atomic_store_n(&state, valid ? Passed : Failed, __ATOMIC_RELEASE);
}
void ProcessAddressSpace::FrameAudit::Fault() {
    uint32_t expected = Running;
    __atomic_compare_exchange_n(&state, &expected, Failed, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}
bool ProcessAddressSpace::FrameAudit::Finish() {
    uint32_t result = Pending;
    if (__atomic_compare_exchange_n(&state, &result, Idle, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return space->AuditFrames();
    while (result == Running) {
        asm volatile("pause");
        result = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    }
    __atomic_store_n(&state, Idle, __ATOMIC_RELEASE);
    return result == Passed;
}

bool ProcessAddressSpace::AuditFrames() const {
    // The two arrays remain sized and placed by capacity. Each check only
    // initializes enough slots for its current ownership records.
    const uint32_t slots = IndexSlots(pageCount);
    uint32_t* layoutFrames = LayoutIndex(true);
    frameIndexRanges[0] = frameIndexRanges[1] = {};
    if (pageLimit > MaximumCapacityPages && pageCount) {
        // File images and dynamic PAE allocations usually occupy separate
        // runs below and above 4 GiB. Keep those runs in physical order if
        // both fit the existing reverse index, including any holes.
        uint32_t firstLow = 0xFFFFFFFFu, lastLow = 0;
        uint32_t firstHigh = 0xFFFFFFFFu, lastHigh = 0;
        for (uint32_t i = 0; i < pageCount; ++i) {
            const uint32_t first = pages[i].frameNumber;
            uint32_t last = first;
            // A run contributes only its endpoints. Check every interior
            // number and never combine the low and high physical banks.
            if (pageCount - i >= 4 && pages[i + 1].frameNumber == first + 1
                && pages[i + 2].frameNumber == first + 2 && pages[i + 3].frameNumber == first + 3
                && HighFrame(first) == HighFrame(first + 3)) {
                last += 3;
                i += 3;
            }
            if (HighFrame(first)) {
                if (first < firstHigh) firstHigh = first;
                if (last > lastHigh) lastHigh = last;
            } else {
                if (first < firstLow) firstLow = first;
                if (last > lastLow) lastLow = last;
            }
        }
        const uint32_t lowCount = firstLow <= lastLow ? lastLow - firstLow + 1 : 0;
        const uint32_t highCount = firstHigh <= lastHigh ? lastHigh - firstHigh + 1 : 0;
        if (lowCount <= slots && highCount <= slots - lowCount) {
            frameIndexRanges[0] = {firstLow, lowCount};
            frameIndexRanges[1] = {firstHigh, highCount};
        }
    }
    const uint32_t directFrameSlots = frameIndexRanges[0].count + frameIndexRanges[1].count;
    ClearIndex(layoutFrames, directFrameSlots ? directFrameSlots : slots);
    const Page* const records = pages;
    if (directFrameSlots) {
        // Index and validate a physical run at the same time. A gap in
        // the frame numbers needs no allocator or kernel alias check.
        for (uint32_t i = 0; i < pageCount;) {
            const uint32_t first = records[i].frameNumber;
            const bool high = HighFrame(first);
            const FrameIndexRange& range = frameIndexRanges[high];
            const uint32_t offset = first - range.first;
            uint32_t* const owners = layoutFrames + offset + (high ? frameIndexRanges[0].count : 0);
            const uint32_t available = range.count - offset;
            const uint32_t limit = pageCount - i < available ? pageCount - i : available;
            uint32_t count = 0;
            // The range ends at or before the bank boundary. Check all
            // frame numbers and all old owners before filling four slots.
            while (limit - count >= 4) {
                const Page* group = records + i + count;
                const uint32_t frame = first + count;
                if (group[0].frameNumber != frame || group[1].frameNumber != frame + 1
                    || group[2].frameNumber != frame + 2 || group[3].frameNumber != frame + 3)
                    break;
                uint32_t* slots = owners + count;
                if (slots[0] | slots[1] | slots[2] | slots[3]) break;
                const uint32_t index = i + count;
                slots[0] = index + 1;
                slots[1] = index + 2;
                slots[2] = index + 3;
                slots[3] = index + 4;
                count += 4;
            }
            if (!count) {
                // A short run or an alias goes through the individual
                // ownership check. Both records must permit sharing.
                const uint32_t record = owners[0];
                if (record && (!SharesFrame(records[i]) || !SharesFrame(records[record - 1])))
                    return false;
                owners[0] = i + 1;
                count = 1;
            }
            if (!ValidDataFrameRun(first, count)) return false;
            i += count;
        }
        return true;
    }

    uint32_t checkedFrames = 0;
    for (uint32_t i = 0; i < pageCount; ++i) {
        const Page& page = records[i];
        uint32_t slot = LayoutHash(page.frameNumber, slots);
        uint32_t count = 0;
        while (layoutFrames[slot]) {
            const Page& other = records[layoutFrames[slot] - 1];
            if (other.frameNumber == page.frameNumber) {
                if (!SharesFrame(page) || !SharesFrame(other)) return false;
                break;
            }
            if (++count == slots)
                return false;
            slot = (slot + 1) & (slots - 1);
        }
        layoutFrames[slot] = i + 1;
        if (i == checkedFrames) {
            const uint32_t first = page.frameNumber;
            const bool high = HighFrame(first);
            count = 1;
            // Group only adjacent physical frames. Leaf identity and
            // permissions still have an independent check for each record.
            while (count < 64 && count < pageCount - i
                && records[i + count].frameNumber == first + count
                && HighFrame(records[i + count].frameNumber) == high)
                ++count;
            if (count >= 4) {
                if (!ValidDataFrameRun(first, count)) return false;
            } else {
                count = 1;
                if (!ValidDataFrame(first)) return false;
            }
            checkedFrames = i + count;
        }
    }
    return true;
}

uint32_t ProcessAddressSpace::AuditPresentSpan(uint32_t first, uint32_t end,
                                               uint32_t* layoutAddresses) const {
    const Page& initial = pages[first];
    const uint32_t tableIndex = (initial.address - UserBase) >> 21;
    const uint32_t table = tables[tableIndex], offset = layoutAddresses[tableIndex];
    const uint32_t leaf = (initial.address >> 12) & 511;
    if (!table || !offset) return 0;

    uint32_t count = pageCount - first;
    if (count > 512 - leaf) count = 512 - leaf;
    const uint32_t remaining = (end - initial.address) >> 12;
    if (count > remaining) count = remaining;
    uint32_t* const addressSlots = layoutAddresses + offset + leaf;
    const uint32_t* const entries = reinterpret_cast<const uint32_t*>(table) + 2 * leaf;
    const uint32_t flags = (uint32_t)PageEntry(0, initial.writable);
    const uint32_t hardwareBits = (uint32_t)(Accessed | Dirty);

    // The caller validated the initial owner and bounds. A change of owner,
    // permissions or record order must go back through those checks. Physical
    // frames need not be contiguous, even within one reservation.
    uint32_t checked = 0;
    for (; checked < count; ++checked) {
        const Page& page = pages[first + checked];
        const uint32_t recordDifference = (page.address ^ (initial.address + checked * 4096)) |
            (page.region ^ initial.region) | (page.regionSlot ^ initial.regionSlot);
        const bool flagDifference = !page.present | (page.writable != initial.writable) |
                                    (page.borrowedImage != initial.borrowedImage);
        if (recordDifference | flagDifference) break;
        const uint32_t expectedLeaf = (page.frameNumber << 12) | flags;
        const uint32_t leafDifference = (entries[2 * checked] & ~hardwareBits) ^ expectedLeaf;
        const uint32_t highDifference = entries[2 * checked + 1] ^ (page.frameNumber >> 20);
        if (leafDifference | highDifference | addressSlots[checked]) return 0;
        addressSlots[checked] = first + checked + 1;
    }
    return checked;
}

template<bool IndexedPae>
bool ProcessAddressSpace::AuditPageRecords(uint16_t* sharedCounts, LeafAudit* audit,
                                          bool& hasUnreservedDynamicPages) const {
    uint32_t presentPages = 0;
    uint32_t* const layoutAddresses = (IndexedPae || denseLayoutAddresses)
        ? LayoutIndex(false) : nullptr;
    const Page* const records = pages;
    const uint32_t directoryShift = (IndexedPae || kernel->pae) ? 21 : 22;
    const uint32_t leafMask = (1U << (directoryShift - 12)) - 1;
    for (uint32_t i = IndexedPae ? linearImagePages : 0; i < pageCount; ++i) {
        const Page& page = records[i];
        if (page.borrowedImage && (!imageSource || page.region || page.writable))
            return Fail(ProcessMemoryBadMapping);
        uint32_t spanEnd = 0;
        if (page.region) {
            const int index = PageRegion(page);
            if (index < 0 || page.address < regions[index].base
                || page.address >= regions[index].base + regions[index].bytes)
                return Fail(ProcessMemoryBadMapping);
            const Region& region = regions[index];
            if (region.sharedFrames) {
                if (!page.present || FrameAddress(page.frameNumber) != region.sharedFrames + (page.address - region.base))
                    return Fail(ProcessMemoryBadMapping);
                ++sharedCounts[index];
            } else {
                spanEnd = region.base + region.bytes;
            }
        } else {
            if (!page.present || page.regionSlot) return Fail(ProcessMemoryBadMapping);
            if (page.address < DynamicBase) spanEnd = DynamicBase;
            // Every validated reservation lies in the dynamic address range.
            if (page.address >= DynamicBase && page.address < dynamicLimit) {
                hasUnreservedDynamicPages = true;
                for (uint32_t ri = 0; ri < regionLimit; ++ri)
                    if (regions[ri].handle && page.address >= regions[ri].base
                        && page.address < regions[ri].base + regions[ri].bytes)
                        return Fail(ProcessMemoryBadMapping);
            }
        }
        if ((!page.present && page.writable) || !UserPage(page.address))
            return Fail(ProcessMemoryBadMapping);
        if (IndexedPae && page.present && spanEnd) {
            const uint32_t count = AuditPresentSpan(i, spanEnd, layoutAddresses);
            if (!count) return Fail(ProcessMemoryBadMapping);
            // The span ends within one table. Only a complete table can
            // be excluded from the remaining nonzero-leaf count.
            if (audit && count == 512) {
                const uint32_t table = (page.address - UserBase) >> 21;
                audit->pending[table / 32] &= ~(1U << (table % 32));
            } else {
                presentPages += count;
            }
            i += count - 1;
            continue;
        }
        // A validated page in the user arena indexes only owned user tables.
        const uint32_t tableIndex = (page.address - UserBase) >> directoryShift;
        const uint32_t table = tables[tableIndex];
        const uint32_t index = (page.address >> 12) & leafMask;
        if (layoutAddresses) {
            const uint32_t offset = layoutAddresses[tableIndex];
            if (!offset || layoutAddresses[offset + index]) return Fail(ProcessMemoryBadMapping);
            layoutAddresses[offset + index] = i + 1;
        }
        if (!table) return Fail(ProcessMemoryBadMapping);
        uint64_t leaf;
        if (IndexedPae) {
            const uint32_t* words = (const uint32_t*)table;
            leaf = words[2 * index] | ((uint64_t)words[2 * index + 1] << 32);
        } else {
            leaf = kernel->entry(table, index);
        }
        if ((leaf & ~(Accessed | Dirty)) != (page.present ? PageEntry(page.frameNumber, page.writable) : 0))
            return Fail(ProcessMemoryBadMapping);
        presentPages += page.present;
    }
    return !audit || CheckLeafCount(presentPages, *audit);
}
bool ProcessAddressSpace::Layout(bool complete, bool* unreservedDynamicPages) const {
    contentLayout = LayoutUnchecked;
    layoutSlots = 0;
    if (!prepared || !kernel || !frames || pageCount > pageLimit
        || (dynamicLimit & 4095) || dynamicLimit <= DynamicBase || dynamicLimit > DynamicLimit
        || pendingPageCount || pendingTableCount)
        return Fail(ProcessMemoryBadState);
    if (!LayoutRoot()) return false;
    if (!MetadataLayout()) return Fail(ProcessMemoryBadAlias);
    // PrepareLayoutAddressIndex rebuilds this workspace below. Most runs
    // already have strictly increasing handles and disjoint ordered ranges.
    static_assert(MaximumContentRegions <= DefaultIndexSlots && MaximumRegions <= DefaultIndexSlots,
                  "region audit fits the smallest address index");
    uint32_t* const order = LayoutIndex(false);
    uint32_t active = 0;
    bool orderedHandles = true, orderedRanges = true;
    for (uint32_t i = 0; i < regionLimit; ++i) {
        const Region& region = regions[i];
        if (!region.handle) {
            if (region.base || region.bytes || region.sharedFrames) return Fail(ProcessMemoryBadMapping);
            continue;
        }
        if (!sealed || region.handle > 0x7FFFFFFFu || (region.base & 4095)
            || !region.bytes || (region.bytes & 4095) || region.base < DynamicBase
            || region.base >= dynamicLimit || region.bytes > dynamicLimit - region.base
            || (region.sharedFrames & 4095))
            return Fail(ProcessMemoryBadMapping);
        if (active) {
            const Region& previous = regions[order[active - 1]];
            if (region.handle <= previous.handle) orderedHandles = false;
            if (region.base < previous.base + previous.bytes) orderedRanges = false;
        }
        order[active++] = i;
    }
    if (!orderedHandles) {
        SortRegionSlots(order, active, [this](uint32_t slot) { return regions[slot].handle; });
        for (uint32_t i = 1; i < active; ++i)
            if (regions[order[i]].handle == regions[order[i - 1]].handle)
                return Fail(ProcessMemoryBadMapping);
    }
    if (!orderedRanges) {
        SortRegionSlots(order, active, [this](uint32_t slot) { return regions[slot].base; });
        for (uint32_t i = 1; i < active; ++i) {
            const Region& previous = regions[order[i - 1]];
            if (regions[order[i]].base < previous.base + previous.bytes)
                return Fail(ProcessMemoryBadMapping);
        }
    }
    // The BSP keeps IRQs masked, and neither pass can change the records,
    // page tables or frame allocator. Join even on an invalid address before
    // returning control to a caller that can reclaim or edit the mappings.
    FrameAudit* audit = complete && pageCount >= 8192 && !remoteExecutions && startFrameAudit
        ? startFrameAudit(*this) : nullptr;
    if (!audit && !AuditFrames()) return Fail(ProcessMemoryBadMapping);
    const uint32_t slots = IndexSlots(pageCount);
    uint16_t sharedCounts[MaximumContentRegions] = {};
    bool hasUnreservedDynamicPages = false;
    LeafAudit leaves = {};
    LeafAudit* pending = complete ? &leaves : nullptr;
    const bool validPages = LayoutDirectories(pending)
        && PrepareLayoutAddressIndex(slots, pending)
        && (kernel->pae && denseLayoutAddresses
            ? AuditPageRecords<true>(sharedCounts, pending, hasUnreservedDynamicPages)
            : AuditPageRecords<false>(sharedCounts, pending, hasUnreservedDynamicPages));
    if (audit && !audit->Finish()) return Fail(ProcessMemoryBadMapping);
    if (!validPages) return false;
    for (uint32_t i = 0; i < regionLimit; ++i)
        if (regions[i].sharedFrames && sharedCounts[i] != regions[i].bytes / 4096)
            return Fail(ProcessMemoryBadMapping);
    layoutSlots = slots;
    contentLayout = pageLimit > MaximumCapacityPages
        ? (complete ? LayoutFullyChecked : LayoutCopyChecked) : LayoutUnchecked;
    if (unreservedDynamicPages) *unreservedDynamicPages = hasUnreservedDynamicPages;
    return true;
}
bool ProcessAddressSpace::Mutable() const {
    if (!prepared) return Fail(ProcessMemoryBadState);
    if (!Context(false)) return false;
    if (sealed) return Fail(ProcessMemorySealed);
    return Layout(true);
}
bool ProcessAddressSpace::RuntimeMutable(bool* unreservedDynamicPages) const {
    if (!prepared || !sealed) return Fail(ProcessMemoryBadState);
    if (!Context(true)) return false;
    if (remoteExecutions) return Fail(ProcessMemoryActive);
#ifndef GTOS_PROCESS_MEMORY_TEST
    if (CurrentDirectory() != directory) return Fail(ProcessMemoryUnsafeContext);
#endif
    if (!Layout(true, unreservedDynamicPages)) return false;
    // All changes to a sealed address space pass here before the first
    // store. Copy indexes may remain valid, but the complete leaf-set
    // proof must be renewed before another CPU may enter the space.
    if (contentLayout == LayoutFullyChecked) contentLayout = LayoutCopyChecked;
    return true;
}
bool ProcessAddressSpace::MapOwnedPage(uint32_t address, bool writable) {
    const uint32_t di = kernel->directoryIndex(address);
    uint32_t table = OwnTable(di), frame = 0;
    const bool newTable = !table;
    if (newTable && !AllocateFrame(table)) return false;
    if (!AllocateFrame(frame)) {
        if (newTable) frames->free(table);
        return false;
    }
    // No fallible operations follow publication. Both newly allocated pages
    // were zeroed through verified identity aliases before becoming visible.
    contentLayout = LayoutUnchecked;
    kernel->writeEntry(table, kernel->leafIndex(address), PageEntry(frame >> 12, writable));
    if (newTable) SetTable(di, table);
    pages[pageCount++] = {address, frame >> 12, 0, writable, true, false, 0};
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::MapNewPage(uint32_t address, bool writable) {
    return MapNewRange(address, 4096, writable);
}
bool ProcessAddressSpace::MapNewRange(uint32_t address, uint32_t bytes, bool writable) {
    InterruptGuard guard;
    if (!Mutable()) return false;
    if (!UserPage(address) || !bytes || (bytes & 4095) || bytes > UserLimit - address)
        return Fail(ProcessMemoryBadRange);
    if (bytes / 4096 > pageLimit - pageCount) return Fail(ProcessMemoryLimit);
    const uint32_t end = address + bytes, before = pageCount;
    for (uint32_t page = address; page < end; page += 4096)
        if (IndexedLayoutPage(page) >= 0) return Fail(ProcessMemoryConflict);
    for (uint32_t page = address; page < end; page += 4096) {
        if (!MapOwnedPage(page, writable)) {
            while (pageCount > before) RemovePage(pageCount - 1);
            return false;
        }
    }
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::ProtectPage(uint32_t address, bool writable) {
    return ProtectRange(address, 4096, writable);
}
#ifdef GTOS_PROCESS_MEMORY_TEST
// A host-only fault point, declared and inert unless the host-test macro is defined. It exists to reach the failure of a
// LATE stage of Create, after earlier stages have already taken frames and mapped pages: without it a unit can only
// starve the allocator, which fails the first stage and therefore never exercises the rollback of a partial acquisition.
// The default profile does not define this macro, so the production path is unchanged.
//
// The witness is part of the seam, not of the test. Every call to ProtectRange records that it was consulted, the page
// count it saw, and whether it refused. A test can then ask the executed path what happened instead of inferring it from
// the return value: "Create returned false" is consistent with failing anywhere, but a recorded consultation that
// refused at page count 2 can only be this stage.
extern "C" uint32_t gtos_process_memory_test_fail_protect_after;
extern "C" uint32_t gtos_process_memory_test_protect_calls;
extern "C" uint32_t gtos_process_memory_test_protect_refusals;
extern "C" uint32_t gtos_process_memory_test_protect_pages_at_refusal;
#endif
bool ProcessAddressSpace::ProtectRange(uint32_t address, uint32_t bytes, bool writable) {
    InterruptGuard guard;
    if (!Mutable()) return false;
#ifdef GTOS_PROCESS_MEMORY_TEST
    ++gtos_process_memory_test_protect_calls;
    if (gtos_process_memory_test_fail_protect_after && pageCount >= gtos_process_memory_test_fail_protect_after) {
        // The seam refuses at this stage, which is the fifth of Create. Everything before it already happened, and the
        // page count recorded here is what it had already acquired.
        ++gtos_process_memory_test_protect_refusals;
        gtos_process_memory_test_protect_pages_at_refusal = pageCount;
        return Fail(ProcessMemoryNoMemory);
    }
#endif
    if (!UserPage(address) || !bytes || (bytes & 4095) || bytes > UserLimit - address)
        return Fail(ProcessMemoryBadRange);
    if (bytes / 4096 > pageLimit) return Fail(ProcessMemoryNotMapped);
    const uint32_t end = address + bytes;
    for (uint32_t page = address; page < end; page += 4096) {
        const int index = IndexedLayoutPage(page);
        if (index < 0) return Fail(ProcessMemoryNotMapped);
        if (writable && pages[index].borrowedImage) return Fail(ProcessMemoryPermission);
    }
    contentLayout = LayoutUnchecked;
    for (uint32_t page = address; page < end; page += 4096) {
        Page& owned = pages[IndexedLayoutPage(page)];
        const uint64_t entry = Leaf(page);
        WriteLeaf(page, writable ? entry | Writable : entry & ~uint64_t(Writable));
        owned.writable = writable;
    }
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::UnmapPage(uint32_t address) {
    InterruptGuard guard;
    if (!Mutable()) return false;
    if (!UserPage(address)) return Fail(ProcessMemoryBadRange);
    const int index = IndexedLayoutPage(address);
    if (index < 0) return Fail(ProcessMemoryNotMapped);
    RemovePage((uint32_t)index);
    error = ProcessMemoryOk;
    return true;
}
void ProcessAddressSpace::RemovePage(uint32_t index) {
    contentLayout = LayoutUnchecked;
    const uint32_t address = pages[index].address;
    const uint32_t di = kernel->directoryIndex(address), number = pages[index].frameNumber;
    const bool borrowed = pages[index].borrowedImage;
    WriteLeaf(address, 0);
    pages[index] = pages[--pageCount];
    pages[pageCount] = {};
    // Ownership and all mappings were validated before any mutation. With BSP
    // interrupts masked the allocator cannot change between validation and free.
    if (!borrowed) FreeDataFrame(number);
    bool occupied = false;
    for (uint32_t i = 0; i < pageCount; ++i)
        if (kernel->directoryIndex(pages[i].address) == di) occupied = true;
    if (!occupied) {
        const uint32_t table = OwnTable(di);
        SetTable(di, 0);
        ClearPage(table); frames->free(table);
    }
}
bool ProcessAddressSpace::Seal() {
    InterruptGuard guard;
    if (!prepared) return Fail(ProcessMemoryBadState);
    if (!Context(false) || !Layout(true)) return false;
    sealed = true;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::RegionRange(uint32_t handle, uint32_t offset, uint32_t bytes,
                                      uint32_t& base) const {
    const int index = FindRegion(handle);
    if (index < 0) return Fail(ProcessMemoryBadState);
    const Region& region = regions[index];
    if (region.sharedFrames) return Fail(ProcessMemoryPermission);
    if ((offset & 4095) || !bytes || (bytes & 4095) || offset > region.bytes
        || bytes > region.bytes - offset) return Fail(ProcessMemoryBadRange);
    base = region.base + offset;
    return true;
}
uint32_t ProcessAddressSpace::ConflictEnd(uint32_t base, uint32_t bytes,
                                          bool unreservedDynamicPages) const {
    uint32_t end = 0;
    for (uint32_t i = 0; i < regionLimit; ++i) {
        const Region& region = regions[i];
        if (region.handle && base < region.base + region.bytes && region.base < base + bytes
            && region.base + region.bytes > end) end = region.base + region.bytes;
    }
    // The validated regions already cover their resident pages. Check image
    // pages separately only when the image has mappings in the dynamic arena.
    if (unreservedDynamicPages) {
        for (uint32_t i = 0; i < pageCount; ++i) {
            const Page& page = pages[i];
            if (!page.region && base < page.address + 4096
                && page.address < base + bytes && page.address + 4096 > end)
                end = page.address + 4096;
        }
    }
    return end;
}
bool ProcessAddressSpace::Reserve(uint32_t bytes, uint32_t alignment, uint32_t hint,
                                  uint32_t& outBase, uint32_t& outHandle) {
    InterruptGuard guard;
    bool unreservedDynamicPages = false;
    if (!RuntimeMutable(&unreservedDynamicPages)) return false;
    if (!ReserveChecked(bytes, alignment, hint, outBase, outHandle, unreservedDynamicPages)) return false;
    // A reservation alone creates no leaf. The complete audit still holds
    // when the scheduler next hands this address space to another CPU.
    if (contentLayout == LayoutCopyChecked) contentLayout = LayoutFullyChecked;
    return true;
}
bool ProcessAddressSpace::ReserveChecked(uint32_t bytes, uint32_t alignment, uint32_t hint,
                                         uint32_t& outBase, uint32_t& outHandle, bool unreservedDynamicPages) {
    if (!bytes || (bytes & 4095) || bytes > dynamicLimit - DynamicBase
        || alignment < 4096 || (alignment & (alignment - 1))) return Fail(ProcessMemoryBadRange);
    if (hint && ((hint & (alignment - 1)) || hint < DynamicBase || hint >= dynamicLimit
        || bytes > dynamicLimit - hint)) return Fail(ProcessMemoryBadRange);
    int slot = -1;
    for (uint32_t i = 0; i < regionLimit; ++i)
        if (!regions[i].handle) { slot = (int)i; break; }
    if (slot < 0) return Fail(ProcessMemoryRegionLimit);
    if (nextRegionHandle > 0x7FFFFFFFu) return Fail(ProcessMemoryHandleExhausted);
    uint64_t candidate = hint ? hint
        : ((uint64_t)DynamicBase + alignment - 1) & ~((uint64_t)alignment - 1);
    while (candidate <= dynamicLimit - bytes) {
        const uint32_t conflict = ConflictEnd((uint32_t)candidate, bytes, unreservedDynamicPages);
        if (!conflict) break;
        if (hint) return Fail(ProcessMemoryConflict);
        candidate = ((uint64_t)conflict + alignment - 1) & ~((uint64_t)alignment - 1);
    }
    if (candidate > dynamicLimit - bytes) return Fail(ProcessMemoryConflict);
    // ConflictEnd proved the reservation is disjoint from all owned pages.
    // Publishing it leaves the checked address and frame indexes intact.
    Region& region = regions[slot];
    region.base = (uint32_t)candidate; region.bytes = bytes;
    region.handle = nextRegionHandle++;
    outBase = region.base; outHandle = region.handle;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::MapSharedFrames(uint32_t firstFrame, uint32_t bytes, bool writable,
                                          uint32_t& outBase, uint32_t& outHandle,
                                          uint32_t checkedResult) {
    InterruptGuard guard;
    bool unreservedDynamicPages = false;
    if (!RuntimeMutable(&unreservedDynamicPages)) return false;
    // The largest shared range spans at most three PAE tables.
    if (!firstFrame || !bytes || ((firstFrame | bytes) & 4095) || bytes > (1U << 22))
        return Fail(ProcessMemoryBadRange);
    if (bytes / 4096 > pageLimit - pageCount) return Fail(ProcessMemoryLimit);
    if (!KernelAlias(firstFrame, bytes, true)) return Fail(ProcessMemoryBadAlias);
    const auto contains = [firstFrame, bytes](uint32_t frame) {
        return frame >= firstFrame && frame - firstFrame < bytes;
    };
    if (contains(directory) || contains(kernelDirectory)
        || (metadataBase && (uint64_t)metadataBase < (uint64_t)firstFrame + bytes
            && (uint64_t)firstFrame < (uint64_t)metadataBase + metadataPages * 4096))
        return Fail(ProcessMemoryBadAlias);
    for (uint32_t i = 0; i < 4; ++i)
        if (contains(directories[i]) || contains(kernel->directories[i]))
            return Fail(ProcessMemoryBadAlias);
    for (uint32_t di = 0; di < DirectoryCount(); ++di)
        if (contains(OwnTable(di)) || contains(DirectoryEntry(di, true) & AddressMask))
            return Fail(ProcessMemoryBadAlias);
    for (uint32_t offset = 0; offset < bytes; offset += 4096) {
        const uint32_t frame = firstFrame + offset;
        // Layout permits duplicate frame ownership only for shared mappings.
        const int owned = IndexedLayoutPage(frame >> 12, true);
        if (!frames->isAllocatedLocked(frame) || (owned >= 0 && !SharesFrame(pages[owned])))
            return Fail(ProcessMemoryBadAlias);
    }

    uint32_t base, handle;
    if (!ReserveChecked(bytes, 4096, 0, base, handle, unreservedDynamicPages)) return false;
    const uint16_t regionSlot = static_cast<uint16_t>(FindRegion(handle));
    Region& region = regions[regionSlot];
    PendingTable* pendingTables = PendingTables();
    const uint32_t lastTable = kernel->directoryIndex(base + bytes - 1);
    for (uint32_t di = kernel->directoryIndex(base); di <= lastTable; ++di) {
        if (OwnTable(di)) continue;
        uint32_t table;
        if (!AllocateFrame(table)) {
            RollbackPending();
            region = {};
            --nextRegionHandle;
            return false;
        }
        pendingTables[pendingTableCount++] = {di, table};
    }
    // The reservation is disjoint from the checked result and the recorded
    // pages have not moved. After allocation there is no failure path. Write
    // the result before appending leaves invalidates these checked indexes.
    if (checkedResult) WriteCheckedUserBytes(checkedResult, &base, sizeof(base));
    const bool audited = contentLayout == LayoutCopyChecked;
    const uint32_t firstPage = pageCount;
    contentLayout = LayoutUnchecked;
    for (uint32_t i = 0; i < pendingTableCount; ++i) {
        const PendingTable& pending = pendingTables[i];
        SetTable(pending.index, pending.frame);
    }
    for (uint32_t offset = 0; offset < bytes; offset += 4096) {
        const uint32_t address = base + offset, frame = firstFrame + offset;
        pages[pageCount++] = {address, frame >> 12, handle, writable, true, false, regionSlot};
        WriteLeaf(address, PageEntry(frame >> 12, writable));
        InvalidatePage(address);
    }
    for (uint32_t i = 0; i < pendingTableCount; ++i) pendingTables[i] = {};
    pendingTableCount = 0;
    region.sharedFrames = firstFrame;
    if (audited && IndexAppendedPages(firstPage)) contentLayout = LayoutFullyChecked;
    outBase = base; outHandle = handle;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::UnmapSharedFrames(uint32_t handle) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    const int index = FindRegion(handle);
    if (index < 0 || !regions[index].sharedFrames) return Fail(ProcessMemoryBadState);
    Region& region = regions[index];
    RemoveRegionPages(handle, region.base, region.bytes, region.sharedFrames);
    region = {};
    error = ProcessMemoryOk;
    return true;
}
void ProcessAddressSpace::InvalidatePage(uint32_t address) const {
    if (CurrentDirectory() != directory) return;
#ifdef GTOS_PROCESS_MEMORY_TEST
    gtos_process_memory_test_invalidate(address);
#else
    asm volatile("invlpg (%0)" : : "r"(address) : "memory");
#endif
}
void ProcessAddressSpace::RollbackPending() {
    PendingPage* pendingPages = PendingPages();
    PendingTable* pendingTables = PendingTables();
    for (uint32_t i = 0; i < pendingPageCount; ++i) {
        FreeDataFrame(pendingPages[i].frameNumber);
        pendingPages[i].address = pendingPages[i].frameNumber = 0;
    }
    for (uint32_t i = 0; i < pendingTableCount; ++i) {
        ClearPage(pendingTables[i].frame); frames->free(pendingTables[i].frame);
        pendingTables[i].index = pendingTables[i].frame = 0;
    }
    pendingPageCount = pendingTableCount = 0;
}
bool ProcessAddressSpace::IndexAppendedPages(uint32_t first) const {
    if (!kernel->pae || !denseLayoutAddresses || layoutSlots != IndexSlots(pageCount)
        || !(frameIndexRanges[0].count || frameIndexRanges[1].count))
        return false;

    // The caller appended checked frames to empty leaves. Shared frames
    // may already have a reverse entry, which can name either mapping.
    // Keep the audit if both indexes can grow in place.
    uint32_t* const addresses = LayoutIndex(false);
    FrameIndexRange ranges[2] = {frameIndexRanges[0], frameIndexRanges[1]};
    uint32_t needed = 0;
    for (uint32_t i = first; i < pageCount; ++i) {
        const Page& page = pages[i];
        if (i != first && page.address <= pages[i - 1].address) return false;
        const uint32_t table = (page.address - UserBase) >> 21;
        if (!addresses[table] && (i == first || ((page.address ^ pages[i - 1].address) >> 21)))
            needed += 512;
        const bool high = HighFrame(page.frameNumber);
        FrameIndexRange& range = ranges[high];
        const uint32_t frame = page.frameNumber;
        if (!range.count) {
            range = {frame, 1};
        } else if (frame < range.first) {
            if (frameIndexRanges[high].count) return false;
            range.count += range.first - frame;
            range.first = frame;
        } else if (frame - range.first >= range.count) {
            range.count = frame - range.first + 1;
        }
    }
    if ((frameIndexRanges[1].count && ranges[0].count != frameIndexRanges[0].count)
        || ranges[0].count > layoutSlots || ranges[1].count > layoutSlots - ranges[0].count)
        return false;

    // A fresh RuntimeMutable audit indexed the leading read-only image
    // tables by record number. Their leaf slots, between the directory
    // and the first explicit table, are unused until the next full audit.
    // Both callers append dynamic pages in ascending address order.
    const uint32_t directories = (UserLimit - UserBase) >> 21;
    if (needed > linearImagePages) return false;
    ClearIndex(addresses + directories, needed);
    uint32_t* const frames = LayoutIndex(true);
    for (unsigned bank = 0, offset = 0; bank < 2; ++bank) {
        for (uint32_t i = frameIndexRanges[bank].count; i < ranges[bank].count; ++i)
            frames[offset + i] = 0;
        frameIndexRanges[bank] = ranges[bank];
        offset += ranges[bank].count;
    }
    uint32_t next = directories;
    for (uint32_t i = first; i < pageCount; ++i) {
        const Page& page = pages[i];
        uint32_t& offset = addresses[(page.address - UserBase) >> 21];
        if (!offset) {
            offset = next;
            next += 512;
        }
        addresses[offset + ((page.address >> 12) & 511)] = i + 1;
        const bool high = HighFrame(page.frameNumber);
        const uint32_t slot = page.frameNumber - ranges[high].first + (high ? ranges[0].count : 0);
        frames[slot] = i + 1;
    }
    return true;
}
bool ProcessAddressSpace::SetPermissions(uint32_t handle, uint32_t offset, uint32_t bytes,
                                        uint32_t protection) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    if (protection != ProcessMemoryNone && protection != ProcessMemoryRead
        && protection != ProcessMemoryReadWrite) return Fail(ProcessMemoryPermission);
    uint32_t base;
    if (!RegionRange(handle, offset, bytes, base)) return false;
    const bool audited = contentLayout == LayoutCopyChecked;
    const uint32_t previousPages = pageCount;
    const uint32_t end = base + bytes;
    // A direct address lookup costs more than one step through the records.
    // Use it when the request covers only a small part of the address space.
    const bool useAddressIndex = denseLayoutAddresses && bytes / 4096 <= previousPages / 4;
    if (protection != ProcessMemoryNone) {
        // Every page will be resident afterwards; reject oversized sparse
        // commits before walking or allocating their otherwise empty range.
        const uint32_t limit = regionLimit == MaximumRegions ? MaximumPages : ContentCommitCapacity(pageLimit);
        if (bytes / 4096 > limit) return Fail(ProcessMemoryLimit);
        PendingPage* pendingPages = PendingPages();
        PendingTable* pendingTables = PendingTables();
        uint32_t missing = 0;
        for (uint32_t address = base; address < end; address += 4096)
            if (IndexedLayoutPage(address) < 0) ++missing;
        if (missing > pageLimit - pageCount) return Fail(ProcessMemoryLimit);
        for (uint32_t address = base; address < end; address += 4096) {
            if (IndexedLayoutPage(address) >= 0) continue;
            const uint32_t di = kernel->directoryIndex(address);
            bool newTable = !OwnTable(di);
            for (uint32_t i = 0; i < pendingTableCount; ++i)
                if (pendingTables[i].index == di) newTable = false;
            if (newTable) {
                uint32_t table;
                if (!AllocateFrame(table)) { RollbackPending(); return false; }
                PendingTable& pending = pendingTables[pendingTableCount++];
                pending.index = di; pending.frame = table;
            }
            uint32_t number;
            if (!AllocateDataFrame(number)) { RollbackPending(); return false; }
            PendingPage& pending = pendingPages[pendingPageCount++];
            pending.address = address; pending.frameNumber = number;
        }
        // No fallible operation follows. Publish only after all allocation,
        // alias validation, and zeroing succeeds, including across PDE edges.
        if (pendingPageCount) contentLayout = LayoutUnchecked;
        const uint16_t regionSlot = static_cast<uint16_t>(FindRegion(handle));
        for (uint32_t i = 0; i < pendingTableCount; ++i) {
            const PendingTable& pending = pendingTables[i];
            SetTable(pending.index, pending.frame);
        }
        for (uint32_t i = 0; i < pendingPageCount; ++i) {
            pages[pageCount++] = {pendingPages[i].address, pendingPages[i].frameNumber, handle,
                                  protection == ProcessMemoryReadWrite, true, false, regionSlot};
            pendingPages[i].address = pendingPages[i].frameNumber = 0;
        }
        for (uint32_t i = 0; i < pendingTableCount; ++i)
            pendingTables[i].index = pendingTables[i].frame = 0;
        pendingPageCount = pendingTableCount = 0;
    }
    const auto applyProtection = [this, protection](Page& page) {
        page.present = protection != ProcessMemoryNone;
        page.writable = protection == ProcessMemoryReadWrite;
        const uint64_t expected = page.present ? PageEntry(page.frameNumber, page.writable) : 0;
        if ((Leaf(page.address) & ~(Accessed | Dirty)) != expected) {
            WriteLeaf(page.address, expected);
            InvalidatePage(page.address);
        }
    };
    if (useAddressIndex) {
        // The checked index still names the original records. New records
        // were appended above and do not enter the index until the next audit.
        for (uint32_t address = base; address < end; address += 4096) {
            const int index = IndexedLayoutPage(address);
            if (index >= 0 && pages[index].region == handle)
                applyProtection(pages[index]);
        }
        for (uint32_t i = previousPages; i < pageCount; ++i)
            applyProtection(pages[i]);
    } else {
        for (uint32_t i = 0; i < pageCount; ++i) {
            Page& page = pages[i];
            if (page.region == handle && page.address >= base && page.address < end)
                applyProtection(page);
        }
    }
    if (audited && (pageCount == previousPages || IndexAppendedPages(previousPages)))
        contentLayout = LayoutFullyChecked;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::SetDataReadOnly(uint32_t address, uint32_t bytes) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    if (!bytes || ((address | bytes) & 4095) || address < UserBase
        || address >= UserLimit || bytes > UserLimit - address)
        return Fail(ProcessMemoryBadRange);
    if (bytes / 4096 > pageLimit) return Fail(ProcessMemoryNotMapped);
    const uint32_t end = address + bytes;
    for (uint32_t page = address; page < end; page += 4096) {
        const int index = IndexedLayoutPage(page);
        if (index < 0 || !pages[index].present) return Fail(ProcessMemoryNotMapped);
        if (pages[index].region) return Fail(ProcessMemoryPermission);
    }
    // Layout and every page were checked. No fallible operation follows.
    for (uint32_t i = 0; i < pageCount; ++i) {
        Page& page = pages[i];
        if (page.address < address || page.address >= end || !page.writable) continue;
        WriteLeaf(page.address, Leaf(page.address) & ~uint64_t(Writable));
        page.writable = false;
        InvalidatePage(page.address);
    }
    error = ProcessMemoryOk;
    return true;
}
void ProcessAddressSpace::RemoveRegionPages(uint32_t handle, uint32_t base, uint32_t bytes,
                                            uint32_t sharedFrames) {
    if (!bytes) return;
    const bool releaseFrames = !sharedFrames;
    const uint32_t end = base + bytes;
    const uint32_t firstTable = kernel->directoryIndex(base), lastTable = kernel->directoryIndex(end - 1);
    bool keepIndex = contentLayout == LayoutCopyChecked && kernel->pae && denseLayoutAddresses &&
        (frameIndexRanges[0].count || frameIndexRanges[1].count);
    if (keepIndex && sharedFrames) {
        // The reverse index names one owner per frame. Rebuild if another
        // mapping of the removed span can still own one of these frames.
        for (uint32_t i = 0; i < regionLimit; ++i) {
            const Region& other = regions[i];
            if (other.sharedFrames && other.handle != handle
                && other.sharedFrames < (uint64_t)sharedFrames + bytes
                && sharedFrames < (uint64_t)other.sharedFrames + other.bytes) {
                keepIndex = false;
                break;
            }
        }
    }
    uint32_t* const addresses = keepIndex ? LayoutIndex(false) : nullptr;
    uint32_t* const framesByOwner = keepIndex ? LayoutIndex(true) : nullptr;
    const auto addressSlot = [addresses](uint32_t address) -> uint32_t& {
        const uint32_t table = (address - UserBase) >> 21;
        return addresses[addresses[table] + ((address >> 12) & 511)];
    };
    const auto frameSlot = [this, framesByOwner](uint32_t frame) -> uint32_t& {
        const bool high = HighFrame(frame);
        const uint32_t slot = frame - frameIndexRanges[high].first +
                              (high ? frameIndexRanges[0].count : 0);
        return framesByOwner[slot];
    };
    // Count ownership even for nonpresent pages and pages from other
    // reservations. Only the last owner may release an empty table.
    uint16_t owned[(DynamicLimit - DynamicBase + 0x1FFFFFu) >> 21] = {};
    for (uint32_t i = 0; i < pageCount; ++i) {
        const uint32_t di = kernel->directoryIndex(pages[i].address);
        if (di >= firstTable && di <= lastTable) ++owned[di - firstTable];
    }
    uint32_t index = 0;
    while (index < pageCount) {
        const Page& page = pages[index];
        if (page.region != handle || page.address < base || page.address >= end) { ++index; continue; }
        contentLayout = LayoutUnchecked;
        const uint32_t address = page.address, number = page.frameNumber;
        const uint32_t di = kernel->directoryIndex(address), table = OwnTable(di);
        WriteLeaf(address, 0);
        --pageCount;
        if (keepIndex) {
            // The removed frame has no other mapping. The moved record
            // may describe shared memory, whose index can name another owner.
            addressSlot(address) = 0;
            frameSlot(number) = 0;
            if (index != pageCount) {
                const Page& moved = pages[pageCount];
                addressSlot(moved.address) = index + 1;
                uint32_t& entry = frameSlot(moved.frameNumber);
                if (entry == pageCount + 1) entry = index + 1;
            }
        }
        pages[index] = pages[pageCount];
        pages[pageCount] = {};
        const bool empty = --owned[di - firstTable] == 0;
        if (empty && keepIndex) addresses[(address - UserBase) >> 21] = 0;
        if (empty) SetTable(di, 0);
        // Flush both leaf and paging-structure caches before either data or
        // the last owned table can be freed and reused by another reservation.
        InvalidatePage(address);
        if (releaseFrames) FreeDataFrame(number);
        if (empty) {
            ClearPage(table); frames->free(table);
        }
    }
    // The checked layout lost only the indexed, allocated leaves above.
    if (keepIndex && layoutSlots == IndexSlots(pageCount))
        contentLayout = LayoutFullyChecked;
}
bool ProcessAddressSpace::Decommit(uint32_t handle, uint32_t offset, uint32_t bytes) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    uint32_t base;
    if (!RegionRange(handle, offset, bytes, base)) return false;
    RemoveRegionPages(handle, base, bytes);
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::Discard(uint32_t handle, uint32_t offset, uint32_t bytes) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    uint32_t base;
    if (!RegionRange(handle, offset, bytes, base)) return false;
    if (bytes / 4096 > MaximumPages) return Fail(ProcessMemoryNotMapped);
    const uint32_t end = base + bytes;
    for (uint32_t address = base; address < end; address += 4096) {
        const int index = IndexedLayoutPage(address);
        if (index < 0 || pages[index].region != handle) return Fail(ProcessMemoryNotMapped);
    }
    // Check the entire range before clearing its first byte. Neither the
    // mappings nor their indices can change under the BSP interrupt guard.
    for (uint32_t address = base; address < end; address += 4096)
        ClearDataFrame(pages[IndexedLayoutPage(address)].frameNumber);
    // Discard writes data only. The full audit in RuntimeMutable still
    // covers every leaf when an AP next enters this address space.
    if (contentLayout == LayoutCopyChecked) contentLayout = LayoutFullyChecked;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::Release(uint32_t handle) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    const int index = FindRegion(handle);
    if (index < 0) return Fail(ProcessMemoryBadState);
    Region& region = regions[index];
    if (region.sharedFrames) return Fail(ProcessMemoryPermission);
    RemoveRegionPages(handle, region.base, region.bytes);
    region = {};
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::Trim(uint32_t handle, uint32_t newBytes) {
    InterruptGuard guard;
    if (!RuntimeMutable()) return false;
    const int index = FindRegion(handle);
    if (index < 0) return Fail(ProcessMemoryBadState);
    Region& region = regions[index];
    if (region.sharedFrames) return Fail(ProcessMemoryPermission);
    if (!newBytes || (newBytes & 4095) || newBytes > region.bytes) return Fail(ProcessMemoryBadRange);
    RemoveRegionPages(handle, region.base + newBytes, region.bytes - newBytes);
    region.bytes = newBytes;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::QueryRegion(uint32_t handle, ProcessMemoryRegionInfo& info) const {
    InterruptGuard guard;
    if (!prepared) return Fail(ProcessMemoryBadState);
    if (!Context(true) || !Layout(true)) return false;
    const int index = FindRegion(handle);
    if (index < 0) return Fail(ProcessMemoryBadState);
    uint32_t resident = 0;
    for (uint32_t i = 0; i < pageCount; ++i) if (pages[i].region == handle) ++resident;
    info.base = regions[index].base; info.bytes = regions[index].bytes; info.residentPages = resident;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::Range(uint32_t address, uint32_t length, bool writable) const {
    if (address < UserBase || address >= UserLimit || length > UserLimit - address)
        return Fail(ProcessMemoryBadRange);
    const uint64_t end = (uint64_t)address + length;
    if (!length) return true;
    for (uint64_t current = address & AddressMask; current < end; current += 4096) {
        const int index = IndexedLayoutPage((uint32_t)current);
        if (index < 0) return Fail(ProcessMemoryNotMapped);
        const Page& page = pages[index];
        if (!page.present || (writable && !page.writable)) return Fail(ProcessMemoryPermission);
        if (pageLimit > MaximumCapacityPages) {
            // The cached record is only an index. Revalidate the live leaf and
            // its supervisor alias before using the physical frame for a copy.
            const uint32_t table = OwnTable(kernel->directoryIndex(page.address));
            if (!table || !ValidDataFrame(page.frameNumber)
                || (kernel->entry(table, kernel->leafIndex(page.address)) & ~(Accessed | Dirty))
                    != PageEntry(page.frameNumber, page.writable)) {
                contentLayout = LayoutUnchecked;
                return Fail(ProcessMemoryBadMapping);
            }
        }
    }
    return true;
}
bool ProcessAddressSpace::Buffer(uint32_t address, uint32_t length, bool writable) const {
    if (!length) return true;
    if (!address || length > AddressLimit - address) return Fail(ProcessMemoryBadAlias);
    const uint64_t end = (uint64_t)address + length;
    const bool pae = kernel->pae;
    const uint32_t directoryPages = pae ? 4 : 1, stride = pae ? 2 : 1;
    const uint32_t ownedTables = kernel->directoryIndex(UserLimit - 1)
        - kernel->directoryIndex(UserBase) + 1;
    const auto translate = [&](uint32_t page, uint32_t& physical) {
        PagingMapping mapping;
        if (!kernel->queryLocked(page, mapping) || mapping.userAccessible
            || mapping.cacheDisabled || (writable && !mapping.writable)) return Fail(ProcessMemoryBadAlias);
        if (mapping.physicalAddress >= AddressLimit) return Fail(ProcessMemoryBadAlias);
        physical = mapping.physicalAddress;
        if (IsMetadataFrame(physical)) return Fail(ProcessMemoryBadAlias);
        if (physical == directory || physical == kernelDirectory) return Fail(ProcessMemoryBadAlias);
        for (uint32_t i = 0; i < 4; ++i)
            if (physical == directories[i] || physical == kernel->directories[i])
                return Fail(ProcessMemoryBadAlias);
        return IndexedLayoutPage(physical >> 12, /*byFrame=*/true) < 0 || Fail(ProcessMemoryBadAlias);
    };
    // Most syscall requests fit in one page. Keep the direct equality
    // check for these and only build spans for multi-page copies.
    const uint32_t base = address & AddressMask;
    uint32_t first;
    if (!translate(base, first)) return false;
    if (end - base <= 4096) {
        for (uint32_t i = 0; i < ownedTables; ++i)
            if (first == tables[i]) return Fail(ProcessMemoryBadAlias);
        for (uint32_t i = 0; i < directoryPages; ++i) {
            const uint32_t* entries = (const uint32_t*)(pae ? kernel->directories[i] : kernelDirectory);
            for (uint32_t word = 0; word < 1024; word += stride)
                if (first == (entries[word] & AddressMask)) return Fail(ProcessMemoryBadAlias);
        }
        return true;
    }
    // A window upload can span hundreds of kernel pages. Compare the two
    // table sets once per contiguous physical run. Every page still needs
    // its own translation, access checks and reverse ownership lookup.
    const auto overlapsTable = [&](uint32_t first, uint32_t last) {
        const uint32_t span = last - first;
        for (uint32_t i = 0; i < ownedTables; ++i)
            if (tables[i] - first <= span) return true;
        // Shared tables are below 4 GiB in both paging modes.
        for (uint32_t i = 0; i < directoryPages; ++i) {
            const uint32_t* entries = (const uint32_t*)(pae ? kernel->directories[i] : kernelDirectory);
            for (uint32_t word = 0; word < 1024; word += stride)
                if ((entries[word] & AddressMask) - first <= span) return true;
        }
        return false;
    };
    uint32_t last = first;
    for (uint64_t current = (uint64_t)base + 4096; current < end; current += 4096) {
        uint32_t physical;
        if (!translate((uint32_t)current, physical)) return false;
        if (physical < last || physical - last != 4096) {
            if (overlapsTable(first, last)) return Fail(ProcessMemoryBadAlias);
            first = physical;
        }
        last = physical;
    }
    return !overlapsTable(first, last) || Fail(ProcessMemoryBadAlias);
}
bool ProcessAddressSpace::CheckCopyLayout() const {
    if (!prepared) return Fail(ProcessMemoryBadState);
    if (!Context(true)) return false;
    if (sealed && contentLayout != LayoutUnchecked) {
        // Mapping changes run Layout(true) before editing the index. Reuse
        // it only if the mutation preserved or updated its ownership slots.
        // Range rechecks the current permissions and leaf before each copy.
        if (!LayoutRoot() || !LayoutDirectories(nullptr)) {
            contentLayout = LayoutUnchecked;
            return false;
        }
    } else {
        // A sealed Content space must already rebuild its ownership index.
        // Count every live leaf as well so the next AP lease can use the
        // completed audit until a mapping mutation invalidates it.
        if (!Layout(sealed && pageLimit > MaximumCapacityPages)) return false;
    }
    return true;
}
bool ProcessAddressSpace::CheckCopyRange(uint32_t address, uint32_t length, bool writable) const {
    if (!Range(address, length, writable)) return false;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::ValidateUserRange(uint32_t address, uint32_t length, bool writable) const {
    InterruptGuard guard;
    return CheckCopyLayout() && CheckCopyRange(address, length, writable);
}
bool ProcessAddressSpace::CopyToUser(uint32_t destination, const void* source, uint32_t length) {
    InterruptGuard guard;
    return CheckCopyLayout() && CopyToUserWithCheckedLayout(destination, source, length);
}
bool ProcessAddressSpace::CopyToUserWithCheckedLayout(uint32_t destination, const void* source, uint32_t length) {
    if (!CheckCopyRange(destination, length, true) || !Buffer((uint32_t)source, length, false)) return false;
    WriteCheckedUserBytes(destination, source, length);
    return true;
}
void ProcessAddressSpace::WriteCheckedUserBytes(uint32_t destination, const void* source, uint32_t length) {
    const uint8_t* input = (const uint8_t*)source;
    while (length) {
        const uint32_t offset = destination & 4095;
        const uint32_t chunk = length < 4096 - offset ? length : 4096 - offset;
        const uint32_t number = pages[IndexedLayoutPage(destination & AddressMask)].frameNumber;
        uint8_t* output = (uint8_t*)(MapDataFrame(number) + offset);
        CopyCheckedBytes(output, input, chunk);
        UnmapDataFrame(number);
        destination += chunk; input += chunk; length -= chunk;
    }
}
bool ProcessAddressSpace::MapFileImageSegment(const process::Elf32LoadSegment& segment,
                                             process::Elf32ReadAt read, void* source) {
    InterruptGuard guard;
    const uint32_t address = segment.virtualAddress;
    if (!read || address < UserBase || address >= UserLimit || !segment.memorySize
        || segment.memorySize > UserLimit - address || segment.fileSize > segment.memorySize
        || segment.fileSize > 0xFFFFFFFFu - segment.fileOffset)
        return Fail(ProcessMemoryBadRange);
    const uint32_t begin = address & AddressMask;
    const uint32_t end = (address + segment.memorySize + 4095) & AddressMask;
    uint32_t index = pageCount;
    if (!MapNewRange(begin, end - begin, segment.flags & process::Elf32Write)) return false;

    // MapNewRange appends new, zeroed low frames in address order and verifies
    // their writable supervisor aliases before publishing any leaf.
    uint32_t bytes = segment.fileSize, fileOffset = segment.fileOffset, offset = address & 4095;
    while (bytes) {
        const uint32_t chunk = bytes < 4096 - offset ? bytes : 4096 - offset;
        void* output = (void*)((pages[index++].frameNumber << 12) + offset);
        if (!read(source, fileOffset, output, chunk)) return false;
        offset = 0;
        fileOffset += chunk;
        bytes -= chunk;
    }
    return true;
}
bool ProcessAddressSpace::BorrowFileImageSegment(ProcessAddressSpace& image, uint32_t firstPage,
                                                 const process::Elf32LoadSegment& segment) {
    InterruptGuard guard;
    if (!Mutable()) return false;
    if (&image == this || !image.sealed || image.kernel != kernel || image.frames != frames ||
        image.imageSource || (imageSource && imageSource != &image))
        return Fail(ProcessMemoryBadState);
    const uint32_t address = segment.virtualAddress;
    if (address < UserBase || address >= UserLimit || !segment.memorySize ||
        segment.memorySize > UserLimit - address || (segment.flags & process::Elf32Write))
        return Fail(ProcessMemoryBadRange);
    const uint32_t begin = address & AddressMask;
    const uint32_t end = (address + segment.memorySize + 4095) & AddressMask;
    const uint32_t count = (end - begin) / 4096;
    if (count > pageLimit - pageCount || firstPage > image.pageCount ||
        count > image.pageCount - firstPage)
        return Fail(ProcessMemoryLimit);
    for (uint32_t page = begin; page < end; page += 4096) {
        if (IndexedLayoutPage(page) >= 0) return Fail(ProcessMemoryConflict);
    }
    if (!image.CheckCopyLayout()) return Fail(image.GetLastError());
    for (uint32_t i = 0; i < count; ++i) {
        const Page& page = image.pages[firstPage + i];
        if (page.address != begin + i * 4096 || page.region || page.writable ||
            !page.present || page.borrowedImage || !image.ValidDataFrame(page.frameNumber) ||
            (image.Leaf(page.address) & ~(Accessed | Dirty)) != PageEntry(page.frameNumber, false))
            return Fail(ProcessMemoryBadMapping);
    }

    // The source only loses its frames after every borrowing space is gone.
    // Nothing can execute here until Admit. Destroy handles partial allocation.
    if (!imageSource) {
        if (image.imageBorrowers == 0xFFFFFFFFU) return Fail(ProcessMemoryLimit);
        imageSource = &image;
        ++image.imageBorrowers;
    }
    contentLayout = LayoutUnchecked;
    for (uint32_t i = 0; i < count; ++i) {
        const Page& page = image.pages[firstPage + i];
        const uint32_t di = kernel->directoryIndex(page.address);
        if (!OwnTable(di)) {
            uint32_t table;
            if (!AllocateFrame(table)) return false;
            SetTable(di, table);
        }
        pages[pageCount++] = {page.address, page.frameNumber, 0, false, true, true, 0};
        WriteLeaf(page.address, PageEntry(page.frameNumber, false));
    }
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::CopyFromUser(void* destination, uint32_t source, uint32_t length) const {
    InterruptGuard guard;
    return CheckCopyLayout() && CopyFromUserWithCheckedLayout(destination, source, length);
}
bool ProcessAddressSpace::CopyFromUserWithCheckedLayout(void* destination, uint32_t source, uint32_t length) const {
    if (!CheckCopyRange(source, length, false) || !Buffer((uint32_t)destination, length, true)) return false;
    ReadCheckedUserBytes(destination, source, length);
    return true;
}
void ProcessAddressSpace::ReadCheckedUserBytes(void* destination, uint32_t source, uint32_t length) const {
    uint8_t* output = (uint8_t*)destination;
    while (length) {
        const uint32_t offset = source & 4095;
        const uint32_t chunk = length < 4096 - offset ? length : 4096 - offset;
        const uint32_t number = pages[IndexedLayoutPage(source & AddressMask)].frameNumber;
        const uint8_t* input = (const uint8_t*)(MapDataFrame(number) + offset);
        CopyCheckedBytes(output, input, chunk);
        UnmapDataFrame(number);
        source += chunk; output += chunk; length -= chunk;
    }
}
bool ProcessAddressSpace::RetainRemoteExecution(RemoteExecution& execution,
                                                uint32_t instruction, uint32_t stack) {
    InterruptGuard guard;
    if (execution.space || !prepared || !sealed || remoteExecutions == 0xFFFFFFFFU)
        return Fail(ProcessMemoryBadState);
    if (!Context(true)) return false;
    if (contentLayout == LayoutFullyChecked) {
        // The BSP owns all mapping changes. An AP can set accessed/dirty
        // bits, but it cannot change ownership or add a leaf.
        if (!CheckCopyLayout()) return false;
    } else if (!Layout(true)) {
        return false;
    }
    if (stack < 16) return Fail(ProcessMemoryBadRange);
    if (!Range(instruction, 1, false) || !Range(stack - 16, 16, true)) return false;
    execution.space = this;
    ++remoteExecutions;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::ReleaseRemoteExecution(RemoteExecution& execution) {
    InterruptGuard guard;
    if (execution.space != this || !remoteExecutions) return Fail(ProcessMemoryBadState);
    if (!Context(true)) return false;
    execution.space = nullptr;
    --remoteExecutions;
    error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::Destroy() {
    InterruptGuard guard;
    if (!prepared) return Fail(ProcessMemoryBadState);
    if (!Context(false)) return false;
    if (remoteExecutions || imageBorrowers) return Fail(ProcessMemoryActive);
    if (!Layout(true)) return false;
    // A sealed process is reclaimable ONLY after the runtime has removed all
    // references and switched CR3. This module cannot inspect scheduler queues.
    contentLayout = LayoutUnchecked;
    for (uint32_t i = 0; i < pageCount;) {
        const uint32_t first = pages[i].frameNumber;
        const bool shared = pages[i].borrowedImage || SharesFrame(pages[i]);
        if (shared || HighFrame(first)) {
            if (!shared) FreeDataFrame(first);
            pages[i++] = {};
            continue;
        }

        // Layout checked each owned frame and its writable kernel alias.
        // Scrub an adjacent low-memory run before returning any of it.
        uint32_t end = i + 1;
        while (end < pageCount && pages[end].frameNumber == first + (end - i)
               && !HighFrame(pages[end].frameNumber) && !pages[end].borrowedImage
               && !SharesFrame(pages[end]))
            ++end;
        const uint32_t address = first << 12;
        ClearPages(address, end - i);
        frames->freeContiguous(address, end - i);
        while (i < end) pages[i++] = {};
    }
    for (uint32_t& table : tables)
        if (table) { ClearPage(table); frames->free(table); table = 0; }
    FreeRoot();
    for (uint32_t i = 0; i < MaximumRegions; ++i)
        inlineRegions[i] = {};
    regions = inlineRegions; regionLimit = MaximumRegions;
    if (metadataBase) {
        ClearPages(metadataBase, metadataPages);
        frames->freeContiguous(metadataBase, metadataPages);
        metadataBase = metadataPages = 0; pages = inlinePages; pageLimit = MaximumPages;
    }
    directory = kernelDirectory = pageCount = layoutSlots = 0; dynamicLimit = DynamicLimit;
    kernel = 0; frames = 0; prepared = sealed = false;
    if (imageSource) {
        --imageSource->imageBorrowers;
        imageSource = 0;
    }
    error = ProcessMemoryOk;
    return true;
}
uint32_t ProcessAddressSpace::DirectoryAddress() const { return directory; }
bool ProcessAddressSpace::QueryStatistics(ProcessMemoryStatistics& info) const {
    InterruptGuard guard;
    if (!prepared || !Context(true) || !Layout(false)) return false;
    ProcessMemoryStatistics result = {pageCount, 0, pageLimit, metadataPages, kernel->pae ? 4u : 0u};
    for (uint32_t i = 0; i < pageCount; ++i) if (pages[i].region) ++result.dynamicPages;
    for (uint32_t table : tables) if (table) ++result.tableFrames;
    info = result; error = ProcessMemoryOk;
    return true;
}
bool ProcessAddressSpace::Prepared() const { return prepared; }
bool ProcessAddressSpace::Sealed() const { return sealed; }
ProcessMemoryError ProcessAddressSpace::GetLastError() const { return error; }
const char* ProcessAddressSpace::ErrorName(ProcessMemoryError value) {
    switch (value) {
        case ProcessMemoryOk: return "ok";
        case ProcessMemoryBadState: return "invalid process memory state";
        case ProcessMemoryBadRange: return "invalid user range or alignment";
        case ProcessMemoryNoMemory: return "no process frame memory";
        case ProcessMemoryConflict: return "user page already mapped";
        case ProcessMemoryNotMapped: return "unmapped user range";
        case ProcessMemoryPermission: return "user write to read-only page";
        case ProcessMemoryLimit: return "process page limit reached";
        case ProcessMemorySealed: return "process mappings sealed";
        case ProcessMemoryActive: return "process directory is active";
        case ProcessMemoryUnsafeContext: return "requires BSP, supported paging, and permitted CR3";
        case ProcessMemoryBadTemplate: return "invalid or overlapping kernel template";
        case ProcessMemoryBadMapping: return "process page tables inconsistent with ownership";
        case ProcessMemoryBadAlias: return "unsafe kernel or physical alias";
        case ProcessMemoryRegionLimit: return "process region limit reached";
        case ProcessMemoryHandleExhausted: return "process region handles exhausted";
        default: return "unknown process memory error";
    }
}

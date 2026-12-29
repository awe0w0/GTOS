#ifndef __GTOS__MEMORY__PROCESS_ADDRESS_SPACE_H
#define __GTOS__MEMORY__PROCESS_ADDRESS_SPACE_H
#include <memory/paging.h>
#include <process/elf32.h>
#include <process/vm_abi.h>
namespace gtos { namespace process {
    class NativeFiles;
    class NativeLoopback;
    class NativeRuntime;
    class NativeSharedMemory;
    class NativeTcp;
} }
namespace gtos { namespace hardwarecommunication { class CpuWorkPool; } }
namespace gtos { namespace memory {
    enum ProcessMemoryError : uint32_t {
        ProcessMemoryOk, ProcessMemoryBadState, ProcessMemoryBadRange,
        ProcessMemoryNoMemory, ProcessMemoryConflict, ProcessMemoryNotMapped,
        ProcessMemoryPermission, ProcessMemoryLimit, ProcessMemorySealed,
        ProcessMemoryActive, ProcessMemoryUnsafeContext, ProcessMemoryBadTemplate,
        ProcessMemoryBadMapping, ProcessMemoryBadAlias,
        ProcessMemoryRegionLimit, ProcessMemoryHandleExhausted
    };
    enum ProcessMemoryProtection : uint32_t {
        ProcessMemoryNone = 0, ProcessMemoryRead = 1, ProcessMemoryReadWrite = 3
    };
    struct ProcessMemoryRegionInfo { uint32_t base, bytes, residentPages; };
    struct ProcessMemoryStatistics {
        uint32_t residentPages, dynamicPages, capacityPages, metadataFrames, tableFrames;
    };
    // BSP-only user mappings with the same paging mode as KernelPaging. It must be enabled and
    // permanently sealed; it and its allocator must outlive every process.
    // No destructor tears mappings down. Before Destroy(), remove ALL runnable
    // references and deferred interrupt/return frames, then switch to kernel CR3.
    // BSP owns mapping changes. APs can enter only with retained execution
    // references and must leave before mappings can change.
    class ProcessAddressSpace {
    public:
        static const uint32_t UserBase = 0x40000000u;
        static const uint32_t UserLimit = 0xC0000000u; // Exclusive.
        static const uint32_t MaximumPages = 256;
        // Large ELF pages + root stack + the existing runtime-page budget.
        static const uint32_t MaximumCapacityPages = 4096 + 2 + MaximumPages;
        // The kernel selects this budget only for a trusted Content launch.
        static const uint32_t MaximumContentCapacityPages = 128 * 1024;
        static const uint32_t MaximumContentFileCapacityPages = 224 * 1024;
        static const uint32_t DynamicBase = 0x80000000u;
        static const uint32_t DynamicLimit = 0xBFFFC000u; // Stack and guards excluded.
        static const uint32_t MaximumRegions = 32;
        // Browser heaps, stacks and video buffers reserve independent ranges.
        static const uint32_t MaximumContentRegions = GTOS_VM_CONTENT_REGION_LIMIT;
        // A single BSP request, stored permanently on an application processor.
        // Only the frame index is written by the worker. The BSP owns the
        // address index and joins before changing any mapping or allocator bit.
        class FrameAudit {
            friend class ProcessAddressSpace;
            friend class gtos::hardwarecommunication::CpuWorkPool;
            enum State : uint32_t { Idle, Pending, Running, Passed, Failed };
            uint32_t state;
            const ProcessAddressSpace* space;
            bool Finish();
        public:
            bool PendingWork() const;
            void Run();
            void Fault();
        };
    private:
        friend class gtos::hardwarecommunication::CpuWorkPool;
        static FrameAudit* (*startFrameAudit)(const ProcessAddressSpace&);
        bool AuditFrames() const;
        friend class gtos::process::NativeFiles;
        friend class gtos::process::NativeLoopback;
        friend class gtos::process::NativeRuntime;
        friend class gtos::process::NativeSharedMemory;
        friend class gtos::process::NativeTcp;
#ifdef GTOS_PROCESS_MEMORY_TEST
        friend struct ProcessMemoryTest;
#endif
        // Map and fill a validated file segment before exposing the CR3 to
        // any task. On read failure the caller destroys the unfinished space.
        bool MapFileImageSegment(const process::Elf32LoadSegment& segment,
                                 process::Elf32ReadAt read, void* source);
        bool BorrowFileImageSegment(ProcessAddressSpace& image, uint32_t firstPage,
                                    const process::Elf32LoadSegment& segment);
        bool PrepareContentFile(KernelPaging&, PhysicalMemoryManager&,
                                uint32_t capacityPages, uint32_t dynamicEnd);
        struct Page {
            // A run of present pages must agree on all of these properties.
            // Use one word, without compiler bitfield order or padding.
            enum : uint32_t { Write = 1, Live = 2, Borrowed = 4, SlotShift = 3 };
            uint32_t address, frameNumber, region, properties;
            static uint32_t LiveProperties(bool writable, uint32_t slot = 0) {
                return (slot << SlotShift) | Live | (writable ? Write : 0u);
            }
            uint32_t RegionSlot() const { return properties >> SlotShift; }
            bool IsWritable() const { return properties & Write; }
            bool IsPresent() const { return properties & Live; }
            bool IsBorrowed() const { return properties & Borrowed; }
            void SetProtection(bool present, bool writable) {
                properties = (properties & ~(Live | Write)) |
                    (present ? Live : 0u) | (writable ? Write : 0u);
            }
        };
        static_assert(sizeof(Page) == 16, "ownership record wire-independent size");
        struct Region { uint32_t base, bytes, handle, sharedFrames; };
        struct PendingPage { uint32_t address, frameNumber; };
        struct PendingTable { uint32_t index, frame; };
        static const uint32_t MaximumContentCommitPages = 16 * 1024;
        KernelPaging* kernel;
        PhysicalMemoryManager* frames;
        ProcessAddressSpace* imageSource;
        uint32_t imageBorrowers;
        uint32_t directory, kernelDirectory, pageCount, remoteExecutions;
        uint32_t directories[4]; // Owned PAE directories addressed by the root.
        uint32_t tables[1024]; // Owned tables indexed within the user arena.
        Page inlinePages[MaximumPages];
        Page* pages; // Authoritative ownership, never inferred from PTEs.
        uint32_t pageLimit, metadataBase, metadataPages, dynamicLimit;
        Region inlineRegions[MaximumRegions];
        Region* regions;
        uint32_t regionLimit;
        // An unaligned four MiB shared range may span three PAE tables.
        // Content keeps its larger transaction scratch in supervisor metadata.
        PendingPage inlinePendingPages[MaximumPages];
        PendingTable inlinePendingTables[3];
        uint32_t pendingPageCount, pendingTableCount;
        bool prepared, sealed;
        // Only large spaces own persistent indexes in supervisor memory.
        // Copy checks validate the requested leaves. Remote execution needs
        // the complete layout proof, including the total set of mapped leaves.
        enum ContentLayoutState : uint8_t { LayoutUnchecked, LayoutCopyChecked, LayoutFullyChecked };
        mutable ContentLayoutState contentLayout;
        mutable uint32_t layoutSlots;
        mutable uint32_t linearImagePages;
        mutable bool denseLayoutAddresses;
        struct FrameIndexRange { uint32_t first, count; };
        mutable FrameIndexRange frameIndexRanges[2];
        mutable ProcessMemoryError error;
        bool Fail(ProcessMemoryError value) const;
        bool Context(bool allowOwnDirectory) const;
        bool KernelPageAlias(uint32_t page, bool writable) const;
        bool KernelAlias(uint32_t address, uint32_t length, bool writable) const;
        uint32_t DirectoryCount() const { return kernel->pae ? 2048 : 1024; }
        uint32_t LeafCount() const { return kernel->pae ? 512 : 1024; }
        bool UserDirectory(uint32_t index) const {
            return index >= kernel->directoryIndex(UserBase) && index <= kernel->directoryIndex(UserLimit - 1);
        }
        uint32_t OwnTable(uint32_t index) const {
            return UserDirectory(index) ? tables[index - kernel->directoryIndex(UserBase)] : 0;
        }
        uint64_t DirectoryEntry(uint32_t index, bool shared) const;
        void WriteDirectoryEntry(uint32_t index, uint64_t value);
        void SetTable(uint32_t index, uint32_t frame);
        uint64_t Leaf(uint32_t address) const {
            return kernel->entry(OwnTable(kernel->directoryIndex(address)), kernel->leafIndex(address));
        }
        void WriteLeaf(uint32_t address, uint64_t value);
        bool ValidPaeRoot(const PhysicalMemoryManager& allocator, uint32_t root,
                          const uint32_t* levels) const;
        bool AllocateRoot();
        void FreeRoot();
        bool LayoutRoot() const;
        struct LeafAudit {
            uint32_t pending[((UserLimit - UserBase) >> 21) / 32];
        };
        bool LayoutDirectories(LeafAudit* audit) const;
        bool CheckLeafCount(uint32_t expected, const LeafAudit& audit) const;
        bool PrepareLayoutAddressIndex(uint32_t slots, LeafAudit* audit) const;
        bool LinearImageTable(uint32_t first, uint32_t table) const;
        uint32_t AuditPresentSpan(uint32_t first, uint32_t end, uint32_t* layoutAddresses) const;
        template<bool IndexedPae>
        bool AuditPageRecords(uint16_t* sharedCounts, LeafAudit* audit,
                              bool& hasUnreservedDynamicPages) const;
        bool Layout(bool complete, bool* unreservedDynamicPages = nullptr) const;
        bool Range(uint32_t address, uint32_t length, bool writable) const;
        bool Buffer(uint32_t address, uint32_t length, bool writable) const;
        bool CheckCopyLayout() const;
        bool CheckCopyRange(uint32_t address, uint32_t length, bool writable) const;
        // The caller holds interrupts disabled and preserves the checked mappings.
        bool CopyToUserWithCheckedLayout(uint32_t destination, const void* source, uint32_t length);
        bool CopyFromUserWithCheckedLayout(void* destination, uint32_t source, uint32_t length) const;
        // Both the kernel buffer and user range have been verified under the same guard.
        void WriteCheckedUserBytes(uint32_t destination, const void* source, uint32_t length);
        void ReadCheckedUserBytes(void* destination, uint32_t source, uint32_t length) const;
        bool Mutable() const;
        bool RuntimeMutable(bool* unreservedDynamicPages = nullptr) const;
        bool IndexAppendedPages(uint32_t first) const;
        bool PrepareWithLimit(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                              uint32_t capacityPages, uint32_t dynamicEnd,
                              uint32_t maximumPages, uint32_t maximumRegions);
        static uint32_t PageMetadataBytes(uint32_t capacityPages);
        uint32_t MetadataFrameCount(uint32_t capacityPages, uint32_t maximumRegions) const;
        static uint32_t ContentCommitCapacity(uint32_t capacityPages);
        PendingPage* PendingPages();
        PendingTable* PendingTables();
        bool IsMetadataFrame(uint32_t address) const;
        uint32_t* LayoutIndex(bool byFrame) const;
        // Layout validates the ownership index. A mutation must update any
        // affected slots or invalidate it. Normal spaces share the scratch
        // indexes and may only use them immediately after Layout.
        int IndexedLayoutPage(uint32_t key, bool byFrame = false) const;
        int FindRegion(uint32_t handle) const;
        int PageRegion(const Page& page) const;
        bool SharesFrame(const Page& page) const;
        bool RegionRange(uint32_t handle, uint32_t offset, uint32_t bytes, uint32_t& base) const;
        uint32_t ConflictEnd(uint32_t base, uint32_t bytes, bool unreservedDynamicPages) const;
        bool ReserveChecked(uint32_t bytes, uint32_t alignment, uint32_t hint,
                            uint32_t& outBase, uint32_t& outHandle, bool unreservedDynamicPages);
        bool AllocateFrame(uint32_t& address);
        bool AllocateDataFrame(uint32_t& number);
        bool ValidDataFrame(uint32_t number) const;
        bool ValidDataFrameRun(uint32_t first, uint32_t count) const;
        uint32_t MapDataFrame(uint32_t number) const;
        void UnmapDataFrame(uint32_t number) const;
        void ClearDataFrame(uint32_t number) const;
        void FreeDataFrame(uint32_t number);
        bool MetadataLayout() const;
        bool MapOwnedPage(uint32_t address, bool writable);
        void RemovePage(uint32_t index);
        void RollbackPending();
        void InvalidatePage(uint32_t address) const;
        void RemoveRegionPages(uint32_t handle, uint32_t base, uint32_t bytes, uint32_t sharedFrames = 0);
        // The endpoint owns the supplied frames until unmap or Destroy().
        // A nonzero result address must already be checked writable under the
        // caller's interrupt guard. The result is published with the mapping.
        bool MapSharedFrames(uint32_t firstFrame, uint32_t bytes, bool writable,
                             uint32_t& outBase, uint32_t& outHandle, uint32_t checkedResult = 0);
        bool UnmapSharedFrames(uint32_t handle);
        ProcessAddressSpace(const ProcessAddressSpace&);
        ProcessAddressSpace& operator=(const ProcessAddressSpace&);
    public:
        class RemoteExecution {
            friend class ProcessAddressSpace;
            ProcessAddressSpace* space;
            RemoteExecution(const RemoteExecution&) = delete;
            RemoteExecution& operator=(const RemoteExecution&) = delete;
        public:
            RemoteExecution() : space(nullptr) {}
        };
        ProcessAddressSpace();
        // Requires kernel CR3 active on BSP. Transactional, including overlap
        // rejection for ANY present kernel PDE in the entire fixed user arena.
        // The allocator must be the identical instance used by sharedKernel.
        bool Prepare(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator);
        // Kernel-only opt-in. Large ownership storage is allocated from checked
        // supervisor identity frames, not from the kernel/trap stack or heap.
        bool Prepare(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                     uint32_t capacityPages);
        // Kernel-selected exclusive dynamic bound, below the root stack guard.
        // Frozen mappings may lie above it; runtime reservations cannot.
        bool Prepare(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                     uint32_t capacityPages, uint32_t dynamicEnd);
        bool PrepareContent(KernelPaging& sharedKernel, PhysicalMemoryManager& allocator,
                            uint32_t capacityPages, uint32_t dynamicEnd);
        // New zeroed data frames, never caller-supplied physical aliases.
        // Mapping/protection changes require unsealed state and kernel CR3.
        bool MapNewPage(uint32_t virtualAddress, bool writable);
        bool MapNewRange(uint32_t address, uint32_t bytes, bool writable);
        bool ProtectPage(uint32_t virtualAddress, bool writable);
        bool ProtectRange(uint32_t address, uint32_t bytes, bool writable);
        bool UnmapPage(uint32_t virtualAddress);
        // Freeze mappings before exposing the CR3 to a runnable task. Idempotent.
        bool Seal();
        // Managed on the BSP. While any AP uses the CR3, keep its mappings
        // fixed and prevent reap. Release only after acquiring an AP's
        // acknowledgement that it has switched out of this address space.
        bool RetainRemoteExecution(RemoteExecution& execution, uint32_t instruction, uint32_t stack);
        bool ReleaseRemoteExecution(RemoteExecution& execution);
        // Runtime operations require sealed state, BSP, and this process's CR3.
        // The test harness also permits kernel CR3, without TLB invalidation.
        // Sizes are positive whole pages; offsets are page aligned. Alignment
        // is a power of two >= 4096. A nonzero hint is exact. Reserve uses no frames.
        // Handles are globally monotonic positive values, never reused on reap.
        // Failure preserves outputs and all existing mappings/content.
        bool Reserve(uint32_t bytes, uint32_t alignment, uint32_t hint,
                     uint32_t& outBase, uint32_t& outHandle);
        // NONE retains committed frames/content, with no present user PTE.
        // R/RW commit holes as zero pages. Other permissions (including EXEC)
        // are refused: non-PAE IA32 cannot provide execute-disable protection.
        bool SetPermissions(uint32_t handle, uint32_t offset, uint32_t bytes, uint32_t protection);
        // Tighten owned resident region-zero pages after whole-range validation.
        // The runtime separately checks loaded data eligibility, excluding code
        // and stacks. Positive whole pages; idempotent, no allocation or RW undo.
        bool SetDataReadOnly(uint32_t address, uint32_t bytes);
        bool Decommit(uint32_t handle, uint32_t offset, uint32_t bytes);
        // Discard clears committed contents without changing permissions; a
        // hole anywhere in the range rejects the entire operation.
        bool Discard(uint32_t handle, uint32_t offset, uint32_t bytes);
        bool Release(uint32_t handle);
        bool Trim(uint32_t handle, uint32_t newBytes);
        // Read-only query also permits kernel CR3. No output on failure.
        bool QueryRegion(uint32_t handle, ProcessMemoryRegionInfo& info) const;
        bool QueryStatistics(ProcessMemoryStatistics& info) const;
        // The capacity is assigned once at admission. Use a checked copy
        // when reporting it to the process.
        uint32_t CapacityPages() const { return pageLimit; }
        uint32_t CapacityRegions() const { return regionLimit; }
        // Full-range validation precedes all copying. Kernel buffers must be
        // mapped trusted supervisor buffers, disjoint from all owned
        // frames and all paging structures. A valid zero-length user address
        // remains inside [UserBase,UserLimit), even when no page is mapped.
        bool ValidateUserRange(uint32_t address, uint32_t length, bool writable) const;
        bool CopyToUser(uint32_t destination, const void* source, uint32_t length);
        bool CopyFromUser(void* destination, uint32_t source, uint32_t length) const;
        uint32_t DirectoryAddress() const;
        bool Prepared() const;
        bool Sealed() const;
        // Explicit deferred reap only. Never frees borrowed kernel frames;
        // refuses an active CR3, a remote execution or inconsistent tables.
        bool Destroy();
        ProcessMemoryError GetLastError() const;
        static const char* ErrorName(ProcessMemoryError value);
    };
} }
#endif

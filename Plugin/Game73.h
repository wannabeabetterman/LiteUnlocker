// Adapted from FufuLauncher/FufuLauncher.UnlockerIsland @ 4955579
// Copyright (c) FufuLauncher Dev Team. AGPL-3.0
#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>

namespace Game73 {
    inline bool isOS = false;
    inline const uint8_t* base = nullptr;

    inline bool SelectImage() {
        base = nullptr;
        auto module = GetModuleHandleW(nullptr);
        isOS = module && module == GetModuleHandleW(L"GenshinImpact.exe");
        if (!module || (!isOS && module != GetModuleHandleW(L"YuanShen.exe"))) return false;
        auto start = reinterpret_cast<const uint8_t*>(module);
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(start);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return false;
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(start + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt->OptionalHeader.SizeOfImage != (isOS ? 0x164CB000 : 0x164BE000) ||
            nt->FileHeader.TimeDateStamp != (isOS ? 0x6B0FEFC5 : 0x6B0FE040)) return false;
        base = start;
        return true;
    }

    struct Location {
        uint32_t rva;
        const char* bytes;
        size_t length;
        template<size_t N>
        constexpr Location(uint32_t offset, const char (&data)[N])
            : rva(offset), bytes(data), length(N - 1) {}
    };

    struct Site {
        Location cn, os;
        bool entry;

        void* Resolve() const {
            const auto& loc = isOS ? os : cn;
            const uint32_t size = isOS ? 0x164CB000 : 0x164BE000;
            if (!base || loc.rva >= size || loc.length > size - loc.rva) return nullptr;
            auto address = const_cast<uint8_t*>(base + loc.rva);
            MEMORY_BASIC_INFORMATION info{};
            if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
                (info.Protect & PAGE_GUARD) ||
                !(info.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) ||
                loc.length > info.RegionSize - (uintptr_t(address) - uintptr_t(info.BaseAddress)) ||
                std::memcmp(address, loc.bytes, loc.length) != 0) return nullptr;
            if (entry) {
                DWORD64 image = 0;
                auto fn = RtlLookupFunctionEntry(DWORD64(address), &image, nullptr);
                if (!fn || image != DWORD64(base) || fn->BeginAddress != loc.rva) return nullptr;
            }
            return address;
        }
    };

    inline constexpr Site SetFrameCount{
        {0x004EBD70, "\xE9\xDB\xF6\xD2\x00\xCC\xCC\xCC"},
        {0x004E6E20, "\xE9\x6B\xC4\xD2\x00\xCC\xCC\xCC"},
        false};
    inline constexpr Site SetSyncCount{
        {0x004E46C0, "\x40\x53\x48\x83\xEC\x20\x8B\xD9\xE8\xA3\x78\xE3\x00\x8B\xD3\x48\x8B\xC8\x48\x83\xC4\x20\x5B\xE9"},
        {0x004DB930, "\x40\x53\x48\x83\xEC\x20\x8B\xD9\xE8\x73\x84\xE3\x00\x8B\xD3\x48\x8B\xC8\x48\x83\xC4\x20\x5B\xE9"},
        true};
    inline constexpr Site ChangeFOV{
        {0x01514310, "\x40\x53\x48\x83\xEC\x60\x0F\x29\x74\x24\x50\x48\x8B\xD9\x0F\x28\xF1\xE8\x2A\xC9\xD4\xFF\x48\x85"},
        {0x0150C150, "\x40\x53\x48\x83\xEC\x60\x0F\x29\x74\x24\x50\x48\x8B\xD9\x0F\x28\xF1\xE8\x2A\xC9\xD4\xFF\x48\x85"},
        true};
    inline constexpr Site StringNew{
        {0x14C13930, "\x48\x85\xC9\x0F\x85\xD7\xFC\x87\xEB\x31\xC0\xC3"},
        {0x14C230A0, "\x48\x85\xC9\x0F\x85\xA7\x85\x86\xEB\x31\xC0\xC3"},
        false};
    inline constexpr Site FindGameObject{
        {0x004CA590, "\x40\x53\x48\x83\xEC\x50\x48\x89\x4C\x24\x60\x48\x8D\x54\x24\x20\x48\x8D\x4C\x24\x60\xE8\x76\xE5"},
        {0x004C2260, "\x40\x53\x48\x83\xEC\x50\x48\x89\x4C\x24\x60\x48\x8D\x54\x24\x20\x48\x8D\x4C\x24\x60\xE8\xE6\xE6"},
        true};
    inline constexpr Site SetActive{
        {0x004C95C0, "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x0F\xB6\xFA\x48\x8B\xD9\x48\x85\xC9\x74\x22\xE8\x36\x36"},
        {0x004C12D0, "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x0F\xB6\xFA\x48\x8B\xD9\x48\x85\xC9\x74\x22\xE8\x26\x36"},
        true};
    inline constexpr Site DisplayFog{
        {0x0152A070, "\x0F\xB6\x02\x88\x01\x8B\x42\x04\x89\x41\x04\xF3\x0F\x10\x52\x14\xF3\x0F\x10\x4A\x10\xF3\x0F\x10"},
        {0x01521EB0, "\x0F\xB6\x02\x88\x01\x8B\x42\x04\x89\x41\x04\xF3\x0F\x10\x52\x14\xF3\x0F\x10\x4A\x10\xF3\x0F\x10"},
        false};
    inline constexpr Site PlayerPerspective{
        {0x09BC2BF0, "\x56\x57\x55\x48\x83\xEC\x20\x80\x3D\x1F\x5D\xB0\xFB\x01\x74\x6C\xF3\x0F\x11\x89\x84\x01\x00\x00"},
        {0x09BBB720, "\x56\x57\x55\x48\x83\xEC\x20\x80\x3D\xDA\xA3\xB1\xFB\x01\x74\x6C\xF3\x0F\x11\x89\x74\x01\x00\x00"},
        true};
    inline constexpr Site EventCamera{
        {0x0CD8EA80, "\x41\x57\x41\x56\x56\x57\x55\x53\x48\x83\xEC\x38\x48\x89\xD7\x48\x89\xCE\x80\x3D\xAD\xF5\x90\xF8"},
        {0x0CD78BC0, "\x41\x57\x41\x56\x56\x57\x55\x53\x48\x83\xEC\x38\x48\x89\xD7\x48\x89\xCE\x80\x3D\x33\xC2\x95\xF8"},
        true};
    inline constexpr Site OpenTeam{
        {0x1010CD10, "\x56\x57\x53\x48\x83\xEC\x40\x0F\x29\x74\x24\x30\x48\x89\xCE\x80\x3D\x32\xD7\x90\xF5\x00\x0F\x84\xF2\x01\x00\x00\x8B\x46\x20\x48\x8B\x7E\x10\x83\xF8\x01"},
        {0x10100540, "\x56\x57\x53\x48\x83\xEC\x40\x0F\x29\x74\x24\x30\x48\x89\xCE\x80\x3D\x49\x34\x91\xF5\x00\x0F\x84\xF2\x01\x00\x00\x8B\x46\x20\x48\x8B\x7E\x10\x83\xF8\x01"},
        true};
    inline constexpr Site TeamTimers{
        {0x1010CE15, "\xF3\x0F\x10\x87\x70\x06\x00\x00\xF3\x0F\x10\xB7\x68\x07\x00\x00\x0F\x2E\xC6\x76\x5F\xE8\x91\xC3\x3B\xF0\xF3\x0F\x58\xF0\xF3\x0F\x11\xB7\x68\x07\x00\x00"},
        {0x10100645, "\xF3\x0F\x10\x87\xB8\x06\x00\x00\xF3\x0F\x10\xB7\xD8\x06\x00\x00\x0F\x2E\xC6\x76\x5F\xE8\x71\x08\x3C\xF0\xF3\x0F\x58\xF0\xF3\x0F\x11\xB7\xD8\x06\x00\x00"},
        false};
    inline constexpr Site TeamReady{
        {0x0A270E90, "\x83\xBA\xD0\x01\x00\x00\x00\x75\x0F\x83\xBA\xB8\x01\x00\x00\x03\x0F\x94\xC0"},
        {0x0A267890, "\x83\xBA\x00\x02\x00\x00\x00\x75\x0F\x83\xBA\xE0\x01\x00\x00\x03\x0F\x94\xC0"},
        false};

    inline constexpr Site CraftPartner{
        {0x09570D00, "\x55\x41\x57\x41\x56\x41\x55\x41\x54\x56\x57\x53\x48\x81\xEC\xE8\x01\x00\x00\x48\x8D\xAC\x24\x80\x00\x00\x00\x48\xC7\x85\x58\x01"},
        {0x0957D210, "\x55\x41\x57\x41\x56\x41\x55\x41\x54\x56\x57\x53\x48\x81\xEC\xE8\x01\x00\x00\x48\x8D\xAC\x24\x80\x00\x00\x00\x48\xC7\x85\x58\x01"},
        true};
    inline constexpr Site CraftEntry{
        {0x08F9EFD0, "\x41\x56\x56\x57\x53\x48\x83\xEC\x48\x48\x89\xCE\x80\x3D\x76\x49\xA9\xFC\x00\x0F\x84\x35\x02\x00"},
        {0x08F9AE30, "\x41\x56\x56\x57\x53\x48\x83\xEC\x48\x48\x89\xCE\x80\x3D\x5C\x1A\xA9\xFC\x00\x0F\x84\x35\x02\x00"},
        true};
    inline constexpr Site CheckCanEnter{
        {0x100B16D0, "\x48\x83\xEC\x38\x80\x3D\xD4\x7A\x96\xF5\x00\x0F\x84\x74\x02\x00\x00\x48\x8B\x05\xA8\xC1\x63\xF5"},
        {0x100FECD0, "\x48\x83\xEC\x38\x80\x3D\x5B\x4C\x91\xF5\x00\x0F\x84\x77\x02\x00\x00\x48\x8B\x05\x68\x7B\x5E\xF5"},
        true};

    struct RegionalOffset {
        uint32_t cn, os;
        uint32_t Get() const { return isOS ? os : cn; }
    };
    namespace Team
    {
        inline constexpr uint32_t IteratorOwner = 0x10;
        inline constexpr uint32_t IteratorState = 0x20;
        inline constexpr RegionalOffset LoadingDuration{0x670, 0x6B8};
        inline constexpr RegionalOffset LoadingElapsed{0x768, 0x6D8};
        inline constexpr RegionalOffset PageTransition{0x1D0, 0x200};
        inline constexpr RegionalOffset PageState{0x1B8, 0x1E0};
        inline constexpr int PageReady = 3;
    }
}

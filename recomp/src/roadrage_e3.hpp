// Startup bindings for the exact XDK 3521 image in game_builds.hpp.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace qilin::roadrage_e3 {

inline constexpr uint32_t kTitleMain = 0x00403110;
inline constexpr uint32_t kRaceTimerTick = 0x0041EA90;
inline constexpr uint32_t kCharacterLocked = 0x00427220;
inline constexpr uint32_t kPlayerVehicleMeshName = 0x0042A1B0;
inline constexpr uint32_t kLocationEnter = 0x0043D7C0;
inline constexpr uint32_t kLocationMessage = 0x0043DDB0;
inline constexpr uint32_t kResolveContact = 0x00420F40;
inline constexpr uint32_t kD3dInitializeDevice = 0x0051D380;
inline constexpr uint32_t kD3dSubmitCommands = 0x00520460;
inline constexpr uint32_t kD3dWaitForCommands = 0x005205A0;
inline constexpr uint32_t kD3dInitializeRenderState = 0x0051CE20;
inline constexpr uint32_t kDirectSoundInitialize = 0x004FF3A0;
inline constexpr uint32_t kDirectSoundSetMixFormat = 0x00500860;
inline constexpr uint32_t kDirectSoundMix = 0x00500910;
inline constexpr uint32_t kCreateTimerList = 0x004C3290;
inline constexpr uint32_t kInitializeTimerList = 0x004C31A0;
inline constexpr uint32_t kAllocateRadObject = 0x004C58D0;
inline constexpr uint32_t kSoundTimerListReturn = 0x004CFE67;
inline constexpr uint32_t kCiAcos = 0x004D438C;
inline constexpr uint32_t kCiAsin = 0x004D4458;
inline constexpr uint32_t kCiPow = 0x004D3E94;
inline constexpr uint32_t kSqrt = 0x004EE2FC;
inline constexpr uint32_t kOutputDebugString = 0x0044F848;
inline constexpr uint32_t kD3dProgramTile = 0x00522DA3;
inline constexpr uint32_t kD3dUnprogramTile = 0x00522FA6;
inline constexpr uint32_t kXNetStartup = 0x0050CE21;
inline constexpr uint32_t kXInitDevices = 0x00535F1A;
inline constexpr uint32_t kXGetDevices = 0x00535F1F;
inline constexpr uint32_t kXInputOpen = 0x00535DD1;
inline constexpr uint32_t kXInputClose = 0x00535E45;
inline constexpr uint32_t kXInputGetState = 0x00535E51;
inline constexpr uint32_t kXInputSetState = 0x00535EC1;
inline const std::vector<uint32_t> kStartupRoots = {
    0x0044F5DF,  // title thread given to CreateThread
    0x0045006E,  // XAPI thread startup, passed to PsCreateSystemThreadEx
    kTitleMain,  // called by the title thread
    0x00424710,  // gameplay event dispatcher called by the game context at 0040082C
    0x004D4924,  // x87 remainder loop selected by the CRT math dispatcher
    0x004EE488,  // x87 atan2 quadrant routine selected by the CRT math dispatcher
    0x00475AC0,  // Pure3D chunk load callback in the vtable at 00545C58
    0x004E9150,  // frontend property setter registered at 004FC4B7
    0x004E9570,  // frontend property setter registered at 004FC66A
    kDirectSoundSetMixFormat,  // called by headless DirectSound initialization
    kDirectSoundMix,  // called by the host PCM capture
    kInitializeTimerList,  // called by the Alpha sound timer-list binding
    kAllocateRadObject,  // allocator used by Rad's timer-list factory
    0x00515EE0,  // D3D adapter count returns one without touching hardware
    0x00515EF0,  // Direct3D_GetDeviceCaps checks the adapter and device type
    0x00516060,  // copies the Alpha SDK's 53-DWORD capability record
    0x005166F0,  // binds the original render target and depth surface
    0x0051CFA0,  // framebuffer bookkeeping called by the headless host binding
    kD3dInitializeRenderState,  // Alpha SDK defaults after binding the framebuffer
    0x005202C0,  // sets up the command-buffer pointers
};
inline constexpr uint32_t kSehProlog = 0x004D414C;
inline constexpr uint32_t kSehEpilog = 0x004D4185;

struct FunctionTable {
    uint32_t begin;
    uint32_t end;
};
// XAPI walks these tables at 0x0044F930 and 0x0044F906. The separate
// "data" section is not one of the standard .rdata/.data vtable sources.
inline constexpr std::array kInitializerTables = {
    FunctionTable{0x00586120, 0x0058612C},
    FunctionTable{0x00587864, 0x00587878},
    FunctionTable{0x00586130, 0x00587860},
};
// D3DDevice_SetRenderState at 005182D0 dispatches states 0x74 through
// 0x89 through these function pointers in the Alpha SDK's D3D section.
inline constexpr FunctionTable kD3dRenderStateHandlers{0x00532E38, 0x00532E90};
// The software mixer dispatches sample conversion and output quantization
// through two adjacent tables in the executable DSOUND section.
inline constexpr FunctionTable kDirectSoundConverters{0x0050CA50, 0x0050CB58};

struct KernelAlias {
    uint32_t alpha;
    uint32_t retail;
};

// Identified by the Alpha call sites and the argument layout. An ordinal
// without a binding retains its own trap address.
inline constexpr std::array kKernelAliases = {
    KernelAlias{13, 15},    // ExAllocatePoolWithTag
    KernelAlias{15, 17},    // ExFreePool
    KernelAlias{63, 67},    // IoCreateSymbolicLink (D: -> CdRom0)
    KernelAlias{95, 99},    // KeDelayExecutionThread
    KernelAlias{123, 128},  // KeQuerySystemTime
    KernelAlias{156, 160},  // KfRaiseIrql
    KernelAlias{157, 161},  // KfLowerIrql
    KernelAlias{160, 164},  // LaunchDataPage
    KernelAlias{162, 166},  // MmAllocateContiguousMemoryEx
    KernelAlias{166, 171},  // MmFreeContiguousMemory
    KernelAlias{176, 181},  // MmQueryStatistics
    KernelAlias{179, 184},  // NtAllocateVirtualMemory
    KernelAlias{183, 187},  // NtClose
    KernelAlias{185, 189},  // NtCreateEvent
    KernelAlias{186, 190},  // NtCreateFile
    KernelAlias{192, 196},  // NtDeviceIoControlFile
    KernelAlias{195, 199},  // NtFreeVirtualMemory
    KernelAlias{196, 200},  // NtFsControlFile
    KernelAlias{199, 202},  // NtOpenFile
    KernelAlias{208, 211},  // NtQueryInformationFile
    KernelAlias{215, 218},  // NtQueryVolumeInformationFile
    KernelAlias{216, 219},  // NtReadFile
    KernelAlias{222, 225},  // NtSetEvent
    KernelAlias{223, 226},  // NtSetInformationFile
    KernelAlias{230, 233},  // NtWaitForSingleObject
    KernelAlias{231, 234},  // NtWaitForSingleObjectEx
    KernelAlias{233, 236},  // NtWriteFile
    KernelAlias{252, 255},  // PsCreateSystemThreadEx
    KernelAlias{255, 258},  // PsTerminateSystemThread
    KernelAlias{273, 277},  // RtlEnterCriticalSection
    KernelAlias{285, 289},  // RtlInitAnsiString
    KernelAlias{287, 291},  // RtlInitializeCriticalSection
    KernelAlias{290, 294},  // RtlLeaveCriticalSection
    KernelAlias{296, 301},  // RtlNtStatusToDosError
    KernelAlias{297, 302},  // RtlRaiseException
};
inline constexpr uint32_t kKernelBuildNumber = 180;
inline constexpr uint32_t kPerformanceCounter = 122;
inline constexpr uint32_t kTickCount = 197;
inline constexpr uint32_t kDebugPrint = 6;
inline constexpr uint32_t kStartupQuery = 327;
inline constexpr uint32_t kStartupQueryReturn = 0x0045376F;

}  // namespace qilin::roadrage_e3

namespace qilin::host {
void register_roadrage_e3_d3d();
void register_roadrage_e3_timer();
}

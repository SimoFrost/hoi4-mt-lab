#pragma once

// Verified 100% unique AOB signatures against hoi4.exe v1.20.2.1 (.text section).
// All RIP-relative displacements and rel32 call/jmp offsets are wildcarded for patch resilience.
namespace hoi4mt::hooks::sigs {

// v1.20.2.1 RVA: 0x025fd4b0 (30 bytes)
inline constexpr const char* kFreeBase = "48 85 C9 74 36 53 48 83 EC 20 4C 8B C1 33 D2 48 8B 0D ?? ?? ?? ?? FF 15 ?? ?? ?? ?? 85 C0";

// v1.20.2.1 RVA: 0x025fd4ec (29 bytes)
inline constexpr const char* kMallocBase = "40 53 48 83 EC 20 48 8B D9 48 83 F9 E0 77 3C 48 85 C9 B8 01 00 00 00 48 0F 44 D8 EB 15";

// v1.20.2.1 RVA: 0x025ff9a0 (26 bytes)
inline constexpr const char* kCallocBase = "40 53 48 83 EC 20 4C 8B C2 48 8B D9 48 85 C9 74 0E 33 D2 48 8D 42 E0 48 F7 F3";

// v1.20.2.1 RVA: 0x02606138 (29 bytes)
inline constexpr const char* kReallocBase = "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 48 85 C9 75 0A 48 8B CA E8 ?? ?? ?? ??";

// v1.20.2.1 RVA: 0x02609524 (34 bytes)
inline constexpr const char* kMsizeBase = "48 83 EC 28 48 85 C9 75 19 E8 ?? ?? ?? ?? C7 00 16 00 00 00 E8 ?? ?? ?? ?? 48 83 C8 FF 48 83 C4 28 C3";

// v1.20.2.1 RVA: 0x02560e20 (23 bytes)
inline constexpr const char* kGetCoreCount = "48 83 EC 28 E8 ?? ?? ?? ?? B9 04 00 00 00 3B C1 0F 42 C1 48 83 C4 28";

// v1.20.2.1 RVA: 0x02564430 (27 bytes)
inline constexpr const char* kInitTaskSystem = "48 89 5C 24 18 57 48 83 EC 30 8B D9 83 F9 FF 75 0A E8 ?? ?? ?? ?? 8D 58 FF EB 16";

// v1.20.2.1 RVA: 0x02564520 (42 bytes)
inline constexpr const char* kInitTaskSystemDefault = "48 89 5C 24 18 57 48 83 EC 30 E8 ?? ?? ?? ?? 41 B9 00 20 00 00 48 8D 15 ?? ?? ?? ?? 41 B8 4A 00 00 00 48 8D 4C 24 20 8D 58 FF";

// v1.20.2.1 RVA: 0x0257d960 (37 bytes)
inline constexpr const char* kParallelForDescCtor = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 30 48 8B 5C 24 68 41 8B E9 41 8B F0";

// v1.20.2.1 RVA: 0x0257dab0 (24 bytes)
inline constexpr const char* kParallelForGetNumThreads = "83 79 1C 03 75 06 B8 01 00 00 00 C3 8B 41 10 2B 41 0C FF C8 03 41 18 99";

// v1.20.2.1 RVA: 0x02563c70 (25 bytes)
inline constexpr const char* kTaskWorkerEntry = "48 89 5C 24 18 48 89 6C 24 20 56 57 41 54 41 56 41 57 48 83 EC 40 48 8B D9";

// v1.20.2.1 RVA: 0x02561fe0 (28 bytes)
inline constexpr const char* kTaskWorkerSleep = "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 85 C0 75 5D 8B 43 4C 3D FF FF FF 7F 74 43";

// v1.20.2.1 RVA: 0x025620c0 (26 bytes)
inline constexpr const char* kTaskSystemWakeWorkers = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 8B 41 18 48 8B F1 90 3B D0 7C 3E";

// v1.20.2.1 RVA: 0x02561c30 (33 bytes)
inline constexpr const char* kTaskGroupWait = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 8B 41 14 48 8D 79 08 83 E8 01 48 8B E9";

// v1.20.2.1 RVA: 0x0255c280 (35 bytes)
inline constexpr const char* kProfilerScopeACtor = "48 89 74 24 18 57 48 83 EC 30 33 C0 48 C7 41 10 FF FF FF FF 38 05 ?? ?? ?? ?? 48 8B F2 48 8B F9 48 89 01";

// v1.20.2.1 RVA: 0x0255c9d0 (45 bytes)
inline constexpr const char* kProfilerScopeADtor = "40 53 48 83 EC 20 48 83 79 10 FF 48 8B D9 0F 84 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 44 8B 15 ?? ?? ?? ?? 41 B9 78 20 00 00";

// v1.20.2.1 RVA: 0x0255c3a0 (27 bytes)
inline constexpr const char* kProfilerScopeBCtor = "48 89 5C 24 10 48 89 6C 24 18 56 57 41 56 48 83 EC 20 49 8B E8 4C 8B F2 48 8B F9";

// v1.20.2.1 RVA: 0x0255ca80 (33 bytes)
inline constexpr const char* kProfilerScopeBDtor = "40 53 48 83 EC 20 48 83 79 08 FF 48 8B D9 74 50 E8 ?? ?? ?? ?? 48 2B 43 08 48 8B 13 B9 78 20 00 00";

// v1.20.2.1 RVA: 0x001f55f0 (24 bytes)
inline constexpr const char* kGameStateHourlyUpdate = "48 89 5C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 F0 EF FF FF";

// v1.20.2.1 RVA: 0x001eb200 (43 bytes)
inline constexpr const char* kGameStateDailyUpdate = "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 C8 48 81 EC 38 01 00 00 0F 29 B4 24 20 01 00 00 4C 8B E9 48 8D 15 ?? ?? ?? ??";

// --- Phase 2 Breakdown & Optimization Targets ---

// v1.20.2.1 RVA: 0x00f93c90 (24 bytes)
inline constexpr const char* kHourlyCombatCareer = "48 8B C4 48 89 48 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 A8";

// v1.20.2.1 RVA: 0x00f4f230 (27 bytes)
inline constexpr const char* kHourlySupplyOrUnit10K = "48 8B C4 88 50 10 48 89 48 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 98";

// v1.20.2.1 RVA: 0x00fa4720 (30 bytes)
inline constexpr const char* kHourlyWeather = "48 8B C4 48 89 58 10 48 89 70 20 55 57 41 56 48 8D 68 A1 48 81 EC D0 00 00 00 0F 29 70 D8";

// v1.20.2.1 RVA: 0x00cb8d10 (36 bytes)
inline constexpr const char* kHourlyStrategicAir = "48 89 5C 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 F0 48 81 EC 10 01 00 00 0F 29 B4 24 00 01 00 00";

// v1.20.2.1 RVA: 0x00f20b00 (44 bytes)
inline constexpr const char* kHourlyStrategicNavy = "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 55 41 54 41 55 41 56 41 57 48 8D 6C 24 C9 48 81 EC B0 00 00 00 4C 8B E9 BF 01 00 00 00";

// v1.20.2.1 RVA: 0x001eebb0 (29 bytes)
inline constexpr const char* kHourlyCountryUpdates = "48 89 5C 24 20 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 D0 EF FF FF";

// v1.20.2.1 RVA: 0x00c10400 (42 bytes)
inline constexpr const char* kHourlySubC10400 = "48 8B C4 48 89 58 10 48 89 70 18 48 89 78 20 55 41 54 41 55 41 56 41 57 48 8D 68 A8 48 81 EC 30 01 00 00 0F 29 70 C8 4C 8B E9";

// v1.20.2.1 RVA: 0x00e02ee0 (43 bytes)
inline constexpr const char* kHourlyFaction = "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 54 41 55 41 56 41 57 48 8D AC 24 E0 FE FF FF 48 81 EC 20 02 00 00 4C 8D 61 20";

// v1.20.2.1 RVA: 0x001ee730 (28 bytes)
inline constexpr const char* kHourlyAIUpdate = "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1 48 81 EC D8 00 00 00 48 8B F2";

// v1.20.2.1 RVA: 0x006db740 (32 bytes)
inline constexpr const char* kHourlySub6DB740 = "48 89 5C 24 08 48 89 74 24 10 55 57 41 56 48 8D 6C 24 B9 48 81 EC E0 00 00 00 49 8B F0 4C 8B F2";

// v1.20.2.1 RVA: 0x015eb620 (37 bytes)
inline constexpr const char* kAdjacencyCheck = "48 89 5C 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 30 FF FF FF 48 81 EC D0 01 00 00 49 8B F0 4C 8B E2";

// v1.20.2.1 RVA: 0x00c86fd0 (33 bytes)
inline constexpr const char* kIsValidTargetA = "48 89 5C 24 10 48 89 74 24 18 57 48 81 EC A0 01 00 00 41 8B F8 48 8B F2 48 8B D9 83 79 7C 00 75 07";

// v1.20.2.1 RVA: 0x00c87130 (37 bytes)
inline constexpr const char* kIsValidTargetB = "48 89 5C 24 08 48 89 74 24 10 57 48 81 EC A0 01 00 00 49 8B F8 48 8B F2 48 8B D9 41 83 38 00 0F 8E ?? ?? ?? ??";

// v1.20.2.1 RVA: 0x00723f00 (35 bytes)
inline constexpr const char* kCountryCalcModifier = "48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 78 FF FF FF 48 81 EC 88 01 00 00 4C 8B F1";

// v1.20.2.1 RVA: 0x020dd890 (38 bytes)
inline constexpr const char* kAICoreUpdateParallel = "48 89 5C 24 08 57 48 83 EC 30 48 8B D9 41 B9 01 00 00 00 4C 8D 05 ?? ?? ?? ?? 33 D2 48 8D 4C 24 20 E8 ?? ?? ?? ??";

// --- Phase 2 Deep X-Ray Diagnostic Targets (only hooked when enable_hourly_breakdown = true) ---
inline constexpr const char* kComp1_7472d0 = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 54 41 56 41 57 48 83 EC 50 48 8B D9";
inline constexpr const char* kComp2_746b60 = "40 56 48 83 EC 20 83 B9 84 04 00 00 00 48 8B F1 0F 8E ?? ?? ?? ?? 8B 81 1C 14 00 00 83 E8 01 48 89 5C 24 30 48 63 D8";
inline constexpr const char* kComp3_f8ce90 = "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B 0B 48 63 43 0C 48 8D 59 08 48 8D 3C C1";
inline constexpr const char* kComp4_edfad0 = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 81 EC 80 00 00 00 0F 29 74 24 70 48 8B E9";
inline constexpr const char* kComp5_7622c0 = "48 89 5C 24 10 57 48 81 EC 30 01 00 00 48 8B D9 83 B9 18 10 00 00 00 0F 85 ?? ?? ?? ?? 83 79 08 00 0F 8E ?? ?? ?? ?? 83 B9 84 04 00 00 00";
inline constexpr const char* kComp6_746c50 = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 56 48 83 EC 50 48 8B F1 83 B9 84 04 00 00 00";
inline constexpr const char* kUnitsA_7612e0 = "48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1 48 81 EC 88 00 00 00 48 8B D9 83 B9 84 04 00 00 00";
inline constexpr const char* kUnitsB_1184710 = "40 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 38 45 33 ED";
inline constexpr const char* kSupply_f4e170 = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 89 4C 24 08 57 41 54 41 55 41 56 41 57 48 83 EC 40";
inline constexpr const char* kSupply_f4e650 = "48 8B C4 4C 89 40 18 89 50 10 48 89 48 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 68 A9";
inline constexpr const char* kSupply_12bfd80 = "48 89 5C 24 20 48 89 54 24 10 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 70";
inline constexpr const char* kSupply_12b8a20 = "48 8B C4 4C 89 40 18 48 89 50 10 48 89 48 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 F8 FE FF FF 48 81 EC C8 01 00 00 0F 29 70 A8 48 8B F1";
// --- Phase 3 Speed-5 Frame Pacing, Daily DAG Concurrency & Overhaul Mod Trigger Cache ---

// v1.20.2.1 RVA: 0x00f8a980 (35 bytes) - CTickCommand::Execute
inline constexpr const char* kTickCommandExecute = "4C 8B DC 49 89 5B 08 49 89 6B 18 49 89 73 20 57 41 54 41 55 41 56 41 57 48 83 EC 50 80 3D ?? ?? ?? ?? 00";

// v1.20.2.1 RVA: 0x00206b30 (37 bytes) - CGameState::UpdateSpeedTimer
inline constexpr const char* kUpdateSpeedTimer = "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 70 0F 29 74 24 60 0F 29 7C 24 50 44 0F 29 44 24 40 0F 28 F9 48 8B F1";

// v1.20.2.1 RVA: 0x00e46a70 (22 bytes) - CInGameIdler::Idle
inline constexpr const char* kCInGameIdlerIdle = "48 8B C4 88 50 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 68 98";

// v1.20.2.1 RVA: 0x00b6f770 (31 bytes) - CAlertManager::Update
inline constexpr const char* kAlertManagerUpdate = "48 89 5C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 B0 48 81 EC 50 01 00 00 48 8B F1";

// v1.20.2.1 RVA: 0x00cb1100 (37 bytes) - CStrategicAir::DailyUpdate
inline constexpr const char* kAirDaily = "48 8B C4 48 89 58 20 48 89 50 10 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 68 A1 48 81 EC E0 00 00 00";

// v1.20.2.1 RVA: 0x00f1c450 (35 bytes) - CStrategicNavy::DailyUpdate
inline constexpr const char* kNavyDaily = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B F1 BF 01 00 00 00 44 8B CF 4C 8D 05 ?? ?? ?? ?? 33 D2";

// v1.20.2.1 RVA: 0x0077af20 (39 bytes) - CDecision::IsAvailable(decision, country_tag*)
inline constexpr const char* kDecisionAvailable = "4C 8B DC 49 89 5B 10 49 89 73 18 57 48 81 EC F0 00 00 00 48 8B F2 48 8B D9 48 83 B9 E0 03 00 00 00 0F 84 ?? ?? ?? ??";

// v1.20.2.1 RVA: 0x00b28a50 (31 bytes) - CFocusBranch::IsAllowed(branch, country_tag*, out_vec, flag)
inline constexpr const char* kBranchAllowed = "48 89 5C 24 08 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 81 EC F0 00 00 00";

// --- Phase 4A: Static zlib 1.2.8 Entrypoints for AVX2/SSE2 zlib-ng Drop-in Bridge ---
inline constexpr const char* kZlibDeflateInit2 = "40 53 57 41 54 41 56 41 57 48 83 EC 20 48 8B 84 24 80 00 00 00";
inline constexpr const char* kZlibDeflate      = "40 53 57 41 56 48 83 EC 20 44 8B F2 48 8B F9 48 85 C9 0F 84 ?? ?? ?? ??";
inline constexpr const char* kZlibDeflateReset = "48 89 5C 24 10 57 48 83 EC 20 48 8B D9 48 85 C9 0F 84 ?? ?? ?? ?? 48 8B 79 28";
inline constexpr const char* kZlibDeflateEnd   = "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 48 85 C9 0F 84 ?? ?? ?? ??";
inline constexpr const char* kZlibInflateInit2 = "40 53 57 48 83 EC 28 8B FA 48 8B D9 4D 85 C0 0F 84 ?? ?? ?? ??";
inline constexpr const char* kZlibInflateInit  = "40 53 48 83 EC 20 48 8B D9 48 85 D2 0F 84 ?? ?? ?? ?? 80 3A 31";
inline constexpr const char* kZlibInflate      = "89 54 24 10 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 58 8B FA";
inline constexpr const char* kZlibInflateEnd   = "40 53 48 83 EC 20 48 8B D9 48 85 C9 74 3D 48 8B 41 28 48 85 C0";
inline constexpr const char* kZlibInflateReset = "48 8B C1 48 85 C9 0F 84 ?? ?? ?? ?? 48 8B 49 28 48 85 C9 74 7A";

// --- Phase 4B: Surgical Zero-RNG, 0-LSB Bit-Exact Simulation Leaf Accelerators ---
// v1.20.2.1 RVA: 0x0257fee0 (21 bytes) - CFixedPoint::SqrtCore
inline constexpr const char* kFixedSqrtCore = "40 53 4C 8B 19 48 8B DA 49 83 FB 01 7F 0C 48 C7 02 00 00 00 00";

// v1.20.2.1 RVA: 0x0257d750 (20 bytes) - CFixedPoint::SqrtInt (d2 distance sqrt)
inline constexpr const char* kFixedSqrtInt = "40 53 48 83 EC 20 48 8B D9 85 D2 7F 10 48 C7 01 00 00 00 00";

// v1.20.2.1 RVA: 0x005a68b0 (21 bytes) - CModifier::GetValue
inline constexpr const char* kModifierGetValue = "48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 20 4C 63 49 0C 33 FF";

// v1.20.2.1 RVA: 0x0233bd70 (99 bytes) - THashMap<CString, void*>::Find (CVariableMap::Find)
inline constexpr const char* kVariableMapFind = "48 89 5C 24 18 55 57 41 56 48 83 EC 50 8B 42 08 48 8B EA 4C 8B 0A 4C 8B F1 48 C7 44 24 70 00 00 00 00 41 BB C5 9D 1C 81 85 C0 7E 31 44 8B D0 90 45 0F B6 01 4D 8D 49 01 41 8D 40 20 0F B6 C8 41 8D 50 BF 80 FA 19 41 0F 47 C8 0F B6 C1 41 33 C3 44 69 D8 93 01 00 01 49 83 EA 01 75 D3 49 63 4E 2C";

} // namespace hoi4mt::hooks::sigs

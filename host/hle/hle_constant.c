// The names the game's modules import whose answer never changes here. A function that takes arguments is given one that takes none: they stay in
// registers nobody reads.
#include "hle_local.h"

uint64_t answer_zero(void) { return 0; }   // nothing to do | success | false | 0
Result answer_failure(void) { return RES_FAIL; }
static int one(void) { return 1; }
static int three(void) { return 3; }
static Result no_such_path(void) { return RES_PATH_NOT_FOUND; }
static Result small_cache(size_t *bytes) { *bytes = 0x1000; return RES_OK; }

// Start of the SDK's services: the console connects to a system process each, the host has none
TAKEOVERS(k_start) = {
    ANSWER("nndiagStartup", answer_zero), ANSWER("_ZN2nn2oe10InitializeEv", answer_zero),
    ANSWER("_ZN2nn3aoc10InitializeEv", answer_zero), ANSWER("_ZN2nn3err26InitializeContextWriterApiEv", answer_zero),
    ANSWER("_ZN2nn2fs24InitializeForApplicationEv", answer_zero), ANSWER("_ZN2nn4pctl10InitializeEv", answer_zero),
    ANSWER("_ZN2nn4diag34InitializeApplicationAbortObserverEv", answer_zero), ANSWER("_ZN2nn7account10InitializeEv", answer_zero),
    ANSWER("_ZN2nn3hid14InitializeNpadEv", answer_zero), ANSWER("_ZN2nn3hid21InitializeTouchScreenEv", answer_zero),
    ANSWER("_ZN2nn4time10InitializeEv", answer_zero), ANSWER("_ZN2nn2ro10InitializeEv", answer_zero),
    ANSWER("_ZN2nn7friends10InitializeEv", answer_zero), ANSWER("nnsslInitialize", answer_zero),
    ANSWER("nnsslFinalize", answer_zero), ANSWER("_ZN2nn3ssl10InitializeEv", answer_zero),
    ANSWER("_ZN2nn3ssl8FinalizeEv", answer_zero), ANSWER("_ZN2nn4nifm10InitializeEv", answer_zero),
    ANSWER("_ZN2nn6socket10InitializeERKNS0_6ConfigE", answer_zero), ANSWER("_ZN2nn6socket10InitializeEPvmmi", answer_zero),
};

// System settings that change nothing here: clocks, screenshots, crash reports, focus handling (focus changes are always told), notifications
TAKEOVERS(k_system) = {
    ANSWER("_ZN2nn2oe16EnableScreenShotEv", answer_zero), ANSWER("_ZN2nn2oe17DisableScreenShotEv", answer_zero),
    ANSWER("_ZN2nn2oe27SetPerformanceConfigurationENS0_15PerformanceModeEi", answer_zero),
    ANSWER("_ZN2nn2oe27SetPerformanceConfigurationEi", answer_zero), ANSWER("_ZN2nn2oe15SetCpuBoostModeENS0_12CpuBoostModeE", answer_zero),
    ANSWER("_ZN2nn2oe17EnableCrashReportEv", answer_zero), ANSWER("_ZN2nn2oe18DisableCrashReportEv", answer_zero),
    ANSWER("_ZN2nn2oe20SetFocusHandlingModeENS0_17FocusHandlingModeE", answer_zero), ANSWER("_ZN2nn2oe28SetResumeNotificationEnabledEb", answer_zero),
    ANSWER("_ZN2nn2oe42SetOperationModeChangedNotificationEnabledEb", answer_zero),
    ANSWER("_ZN2nn2oe44SetPerformanceModeChangedNotificationEnabledEb", answer_zero), ANSWER("_ZN2nn2ec24ShowShopAddOnContentListEv", answer_zero),
    ANSWER("_ZN2nn2oe16GetOperationModeEv", one), ANSWER("_ZN2nn2oe18GetPerformanceModeEv", one),
};

// Files: the host writes through its page cache and mounts stay; there is no access log and no add-on content
TAKEOVERS(k_files) = {
    ANSWER("_ZN2nn2fs7UnmountEPKc", answer_zero), ANSWER("_ZN2nn2fs9FlushFileENS0_10FileHandleE", answer_zero),
    ANSWER("_ZN2nn2fs12SetAllocatorEPFPvmEPFvS1_mE", answer_zero), ANSWER("_ZN2nn2fs25EnableGlobalFileDataCacheEPvm", answer_zero),
    ANSWER("_ZN2nn2fs6detail18IsEnabledAccessLogEj", answer_zero), ANSWER("_ZN2nn2fs6detail18IsEnabledAccessLogEv", answer_zero),
    ANSWER("_ZN2nn2fs17MountAddOnContentEPKciPvm", no_such_path), ANSWER("_ZN2nn2fs22QueryMountRomCacheSizeEPm", small_cache),
    ANSWER("_ZN2nn2fs31QueryMountAddOnContentCacheSizeEPmi", small_cache),
};

// Controllers: one full controller, nothing else to set up; no mouse, no gestures, no motion sensor
TAKEOVERS(k_hid) = {
    ANSWER("_ZN2nn3hid22SetSupportedNpadIdTypeEPKjm", answer_zero),
    ANSWER("_ZN2nn3hid24SetSupportedNpadStyleSetENS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", answer_zero),
    ANSWER("_ZN2nn3hid29SetNpadHandheldActivationModeENS0_26NpadHandheldActivationModeE", answer_zero),
    ANSWER("_ZN2nn3hid29GetNpadHandheldActivationModeEv", answer_zero), ANSWER("_ZN2nn3hid20GetNpadJoyAssignmentERKj", answer_zero),
    ANSWER("_ZN2nn3hid21ShowControllerSupportERKNS0_20ControllerSupportArgE", answer_zero),
    ANSWER("_ZN2nn3hid13GetMouseStateEPNS0_10MouseStateERKNS0_11MouseHandleE", answer_zero), ANSWER("_ZN2nn3hid14DisconnectNpadERKj", answer_zero),
    ANSWER("_ZN2nn3hid14GetMouseHandleEv", answer_zero), ANSWER("_ZN2nn3hid14GetMouseStatesEPNS0_10MouseStateEiRKNS0_11MouseHandleE", answer_zero),
    ANSWER("_ZN2nn3hid15InitializeMouseERKNS0_11MouseHandleE", answer_zero),
    ANSWER("_ZN2nn3hid16GetGestureStatesEPNS0_12GestureStateEi", answer_zero), ANSWER("_ZN2nn3hid17InitializeGestureEii", answer_zero),
    ANSWER("_ZN2nn3hid17InitializeGestureEv", answer_zero), ANSWER("_ZN2nn3hid18InitializeKeyboardEv", answer_zero),
    ANSWER("_ZN2nn3hid18SwapNpadAssignmentERKjS2_", answer_zero), ANSWER("_ZN2nn3hid19GetDebugMouseHandleEv", answer_zero),
    ANSWER("_ZN2nn3hid20StopLrAssignmentModeEv", answer_zero), ANSWER("_ZN2nn3hid21InitializeTouchScreenEii", answer_zero),
    ANSWER("_ZN2nn3hid21StartLrAssignmentModeEv", answer_zero), ANSWER("_ZN2nn3hid23MergeSingleJoyAsDualJoyERKjS2_", answer_zero),
    ANSWER("_ZN2nn3hid24ShowControllerStrapGuideEv", answer_zero), ANSWER("_ZN2nn3hid28SetNpadJoyAssignmentModeDualERKj", answer_zero),
    ANSWER("_ZN2nn3hid28ShowControllerFirmwareUpdateERKNS0_27ControllerFirmwareUpdateArgE", answer_zero),
    ANSWER("_ZN2nn3hid30SetNpadJoyAssignmentModeSingleEPjRKjNS0_17NpadJoyDeviceTypeE", answer_zero),
    ANSWER("_ZN2nn3hid30SetNpadJoyAssignmentModeSingleERKj", answer_zero),
    ANSWER("_ZN2nn3hid30SetNpadJoyAssignmentModeSingleERKjNS0_17NpadJoyDeviceTypeE", answer_zero), ANSWER("_ZN2nn3hid19GetPlayerLedPatternERKj", one),
    ANSWER("_ZN2nn3hid24GetSupportedNpadStyleSetEv", three),
    ANSWER("_ZN2nn3hid22GetNpadControllerColorEPNS0_19NpadControllerColorERKj", answer_failure),
    ANSWER("_ZN2nn3hid22GetNpadControllerColorEPNS0_19NpadControllerColorES2_RKj", answer_failure),
    ANSWER("_ZN2nn3hid25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE", answer_zero),
    ANSWER("_ZN2nn3hid6detail19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi", answer_zero),
    ANSWER("_ZN2nn3hid6detail20IsVibrationPermittedEPb", answer_zero), ANSWER("_ZN2nn3hid6detail15PermitVibrationEb", answer_zero),
    ANSWER("_ZN2nn3hid6detail25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE", answer_zero),
    ANSWER("_ZN2nn3hid6detail22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE", answer_zero),
    ANSWER("_ZN2nn3hid6detail18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE", answer_zero),
    ANSWER("_ZN2nn3hid6detail21EnqueueVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE", answer_zero),
    ANSWER("_ZN2nn3hid6detail28FlushEnqueuedVibrationValuesEv", answer_zero),
    ANSWER("_ZN2nn3hid6detail23GetActualVibrationValueEPNS0_14VibrationValueERKNS0_21VibrationDeviceHandleE", answer_zero),
    ANSWER("_ZN2nn3hid6detail24IsVibrationDeviceMountedEPbRKNS0_21VibrationDeviceHandleE", answer_zero),
    ANSWER("_ZN2nn3hid20IsVibrationPermittedEv", one), ANSWER("_ZN2nn3hid18StartSixAxisSensorERKNS0_19SixAxisSensorHandleE", answer_zero),
    ANSWER("_ZN2nn3hid17StopSixAxisSensorERKNS0_19SixAxisSensorHandleE", answer_zero),
    ANSWER("_ZN2nn3hid22GetSixAxisSensorStatesEPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE", answer_zero),
    ANSWER("_ZN2nn3hid25EnableSixAxisSensorFusionERKNS0_19SixAxisSensorHandleEb", answer_zero),
    ANSWER("_ZN2nn3hid32SetSixAxisSensorFusionParametersERKNS0_19SixAxisSensorHandleEff", answer_zero),
    ANSWER("_ZN2nn3hid34ResetSixAxisSensorFusionParametersERKNS0_19SixAxisSensorHandleE", answer_zero),
    ANSWER("_ZN2nn3hid25SetGyroscopeZeroDriftModeERKNS0_19SixAxisSensorHandleERKNS0_22GyroscopeZeroDriftModeE", answer_zero),
    ANSWER("_ZN2nn3hid41IsFirmwareUpdateAvailableForSixAxisSensorERKNS0_19SixAxisSensorHandleE", answer_zero),
    ANSWER("_ZN2nn3hid21IsSixAxisSensorAtRestERKNS0_19SixAxisSensorHandleE", one),
    ANSWER("_ZN2nn3hid28IsSixAxisSensorFusionEnabledERKNS0_19SixAxisSensorHandleE", one),
    ANSWER("_ZN2nn3hid25GetGyroscopeZeroDriftModeERKNS0_19SixAxisSensorHandleE", one),
};

// Modules loaded while the game runs: it ships none, and the host could not run one that was not rewritten
TAKEOVERS(k_modules) = {
    ANSWER("_ZN2nn2ro18RegisterModuleInfoEPNS0_16RegistrationInfoEPKv", answer_zero),
    ANSWER("_ZN2nn2ro20UnregisterModuleInfoEPNS0_16RegistrationInfoE", answer_zero), ANSWER("_ZN2nn2ro12UnloadModuleEPNS0_6ModuleE", answer_zero),
    ANSWER("_ZN2nn2ro12ProtectRelroEPKvS2_S2_S2_S2_", answer_zero), ANSWER("_ZN2nn2ro10LoadModuleEPNS0_6ModuleEPKvPvmi", answer_failure),
    ANSWER("_ZN2nn2ro18LookupModuleSymbolEPmPKNS0_6ModuleEPKc", answer_failure),
};

// Movies and audio: the host decodes in memory of its own, on threads of its own
TAKEOVERS(k_media) = {
    ANSWER("_ZN5movie12SetAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", answer_zero), ANSWER("_ZN5movie11SetCoreMaskEm", answer_zero),
    ANSWER("_ZN5movie6BufferD1Ev", answer_zero), ANSWER("_ZN2nn5audio26SetAudioDeviceOutputVolumeEPKNS0_15AudioDeviceNameEf", answer_zero),
};

// The profanity filter's word list is in the console's system data
TAKEOVERS(k_words) = {
    ANSWER("_ZN2nn3ngc15ProfanityFilterC1Ev", answer_zero), ANSWER("_ZN2nn3ngc15ProfanityFilterD1Ev", answer_zero),
    ANSWER("_ZN2nn3ngc15ProfanityFilter17GetContentVersionEv", answer_zero),
};

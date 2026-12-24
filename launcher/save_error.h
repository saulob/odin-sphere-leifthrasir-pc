// Why an operation on a save did not happen.
#pragma once

namespace osl {

enum class SaveError {
    kNone,
    kGameActive,
    kSaveInvalid,
    kDestinationInvalid,
    kDestinationChanged,
    kWrongDestination,
    kSourceRefused,
    kBackupFailed,
    kWriteFailed,
    kReplaceFailed,
    kExportRefused,
    kExportExists,
    kBackupNotValid,
    kBackupOfOtherSave,
    kBackupMissing,
    kBackupChanged,
    kBackupIsLink,
    kNotABackup,
    kDeleteFailed,
    kDeleteInfoFailed,
};
inline constexpr SaveError kLastSaveError = SaveError::kDeleteInfoFailed;

const char* SaveErrorText(SaveError error); // English; drawn through Tr. Empty for kNone.

} // namespace osl

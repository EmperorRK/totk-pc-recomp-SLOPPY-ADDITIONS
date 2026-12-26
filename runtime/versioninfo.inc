/* The VERSIONINFO resource of totk.exe (runtime/totk.rc) and TotK-Setup.exe (installer/launcher/launcher.rc). The
   including file defines TOTK_FILE_DESCRIPTION, TOTK_INTERNAL_NAME and TOTK_ORIGINAL_FILENAME first.
   totk_version.h comes from the build folder: tools/build_parts.py version_header writes it for totk.rc and
   tools/make_release.py build_launcher for launcher.rc. Explorer shows these fields under Properties > Details, and
   antivirus heuristics count an exe without them against it. */
#include "totk_version.h"

1 VERSIONINFO
FILEVERSION TOTK_VERSION_NUMBERS
PRODUCTVERSION TOTK_VERSION_NUMBERS
FILEFLAGSMASK 0x3f
FILEFLAGS 0x0
FILEOS 0x40004
FILETYPE 0x1
FILESUBTYPE 0x0
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "CompanyName", "TotK Recomp SLOPPY ADDITIONS (open source)"
            VALUE "FileDescription", TOTK_FILE_DESCRIPTION
            VALUE "FileVersion", TOTK_VERSION_TEXT
            VALUE "InternalName", TOTK_INTERNAL_NAME
            VALUE "LegalCopyright", "MIT License, TotK Recomp contributors"
            VALUE "OriginalFilename", TOTK_ORIGINAL_FILENAME
            VALUE "ProductName", "TotK Recomp SLOPPY ADDITIONS"
            VALUE "ProductVersion", TOTK_VERSION_TEXT
            VALUE "Comments", "https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END

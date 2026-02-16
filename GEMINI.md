# Overlook

A forex trading algorithm tinkering project using Ultimate++. It allows testing algorithms outside the limitations of MT4.

## Project Structure

- `src/Overlook/`: Main application source code.
- `src/plugin/`: Plugins, including MetaTrader 4 (MT4) connection.
- `src/MailClient/`, `src/PushNotification/`, `src/RemoteProto/`, `src/SubWindowCtrl/`, `src/Upkeeper/`: Supporting packages and tools.
- `src/android/`: Android-specific files.
- `docs/`: Documentation and screenshots.

## Build and Run

The project uses the Ultimate++ (U++) framework.

### Prerequisites

- Ultimate++ installed.
- `umk` (U++ make tool) available in PATH or `bin/` directory.
- `ConvNetCpp` repository cloned to `~/Dev/ConvNetCpp`.

### Building

A `script/build.py` script is provided to simplify building with `umk`.

To build the main `Overlook` application:

```bash
python3 script/build.py Overlook
```

### Running

1.  Run the `MT4Connection.mq4` script (found in `src/plugin/MQL4`) in MetaTrader 4.
2.  Ensure `MT4ConnectionDll.dll` is in the MT4 `Libraries` folder.
3.  Run "Load Server History" in MT4.
4.  Restart MT4 to save history data.
5.  Start the `Overlook` executable.

## Technical Details

- **UI Style:** Classical Windows desktop program interface (Windows XP / year 2003 style).
- **Language:** C++ (with U++ specific macros and classes).
- **Communication:** Uses a custom data bridge to communicate with MT4.

## Recent Fixes (February 2026)

- Ported and fixed `ConvNetCpp` dependency:
    - Implemented missing `ForwardImpl`, `BackwardImpl`, etc. for CRTP layers in `CrtpLayers.cpp`.
    - Fixed circular dependencies and missing headers.
    - Specialized `is_trivially_relocatable` for U++ compatibility.
- Fixed `Overlook` compilation issues:
    - Updated `libcurl` to `curl` for Linux linking.
    - Resolved ambiguous `String` conversions.
    - Fixed `FormatDoubleFix` and `ASSERT` macro usage.
    - Added missing virtual destructors and return statements.
    - Wrapped Windows-specific code (sound, notifications) in `PLATFORM_WIN32` blocks.
- Resolved multiple `main` definitions in `plugin/cctz`.
- Successfully built executable at `bin/Overlook`.

# Zoom Audio Listener

A minimal Windows C++ bot that joins a Zoom meeting with video off and its
microphone muted, subscribes to the mixed raw audio stream, and discards every
audio frame after calculating a level statistic. It does not record audio to a
file, transcribe it, send it elsewhere, or interact with the meeting.

Current application version: **0.1.1**. Verified against Zoom Meeting SDK for
Windows **7.1.5.43953**.

## Important Zoom requirements

Raw audio uses Zoom's raw-recording API. The meeting host must make the bot host
or co-host, grant it local-recording permission, or provide the appropriate
recording authorization. Zoom displays its normal recording/consent indicators;
this project does not bypass them. Obtain consent from all participants and
follow the laws and policies that apply to your meeting.

Beginning March 2, 2026, an app joining a meeting hosted outside its developer
account must be reviewed by Zoom and use user attribution such as ZAK or an On
Behalf Of (OBF) token. For same-account participant joins, a Meeting SDK JWT is
normally sufficient. See Zoom's [Windows SDK setup guide][windows-guide] and
[Meeting SDK authorization guide][auth-guide].

## Prerequisites

- Windows 10/11 x64
- Visual Studio 2019 or newer with **Desktop development with C++**
- CMake 3.20 or newer
- A Zoom General App with Meeting SDK enabled
- The wrapperless Zoom Meeting SDK for Windows (download requires a Zoom
  Marketplace developer login)
- A short-lived Meeting SDK JWT generated on a trusted backend

Do not put Client Secrets in this project. The executable accepts only a
pre-generated JWT through an environment variable.

## SDK layout and build

The build automatically detects the SDK in the sibling directory used by this
workspace:

```text
C:\dev\
  zoom-audio-listener\
  zoom-sdk-windows\
```

Alternatively, extract the SDK into `SDK` (ignored by Git), so the project
contains:

```text
SDK/
  x64/
    bin/
    h/zoom_sdk.h
    lib/sdk.lib
```

Then build from a Visual Studio developer PowerShell:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

For an SDK stored anywhere else, configure with
`-DZOOM_SDK_PATH=C:\path\to\zoom-sdk-windows-master`.

The build copies all required Zoom DLLs beside the executable.

## Run

Create a fresh JWT for the meeting, then set secrets only in the current
PowerShell process:

```powershell
$env:ZOOM_MEETING_SDK_JWT = '<short-lived Meeting SDK JWT>'
$env:ZOOM_MEETING_PASSCODE = '<meeting passcode>'
# For an approved app joining an external-account meeting, set one as required:
# $env:ZOOM_MEETING_ZAK = '<ZAK>'
# $env:ZOOM_MEETING_OBF_TOKEN = '<OBF token>'

.\build\Release\zoom_audio_listener.exe --meeting 12345678901 --name 'Audio Listener'
```

The bot requests local-recording permission after entering. Once the host grants
it, output similar to this confirms that audio callbacks are arriving:

```text
Listening to mixed meeting audio; no audio is being saved.
audio: 32000 Hz, 1 channel(s), 250 frames, 160000 bytes, RMS 0.0312
```

Press Ctrl+C to unsubscribe, stop raw recording, leave, and clean up the SDK.

## Test without the proprietary SDK

The PCM level meter can be built and tested independently:

```powershell
cmake -S . -B build-test -DZOOM_AUDIO_LISTENER_BUILD_BOT=OFF
cmake --build build-test
ctest --test-dir build-test --output-on-failure
```

## Troubleshooting

- **Authentication fails:** generate a new JWT and check its `appKey`, `mn`,
  `role`, `iat`, `exp`, and `tokenExp` claims.
- **External meeting join fails:** confirm the app has passed Zoom review and the
  ZAK/OBF token matches the user and meeting.
- **Waiting for permission:** the host must approve the local-recording request.
- **No audio frames:** make sure computer audio is available, the bot is not in
  the waiting room, permission remains granted, and the correct SDK DLLs are next
  to the executable.
- **Interface compile errors after an SDK upgrade:** Zoom occasionally adds pure
  virtual callbacks. Compare the delegate classes in `src/main.cpp` with the
  headers bundled in that exact SDK release.

[windows-guide]: https://developers.zoom.us/docs/meeting-sdk/windows/get-started/download/
[auth-guide]: https://developers.zoom.us/docs/meeting-sdk/auth/

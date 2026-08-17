#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "audio_level_meter.h"
#include "zoom_sdk.h"
#include "auth_service_interface.h"
#include "meeting_service_interface.h"
#include "meeting_service_components/meeting_audio_interface.h"
#include "meeting_service_components/meeting_participants_ctrl_interface.h"
#include "meeting_service_components/meeting_recording_interface.h"
#include "rawdata/rawdata_audio_helper_interface.h"
#include "rawdata/zoom_rawdata_api.h"
#include "zoom_sdk_raw_data_def.h"

namespace {

using namespace ZOOMSDK;
using namespace std::chrono_literals;

std::atomic_bool g_interrupt_requested{false};

BOOL WINAPI ConsoleHandler(DWORD signal) {
  if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT ||
      signal == CTRL_CLOSE_EVENT) {
    g_interrupt_requested.store(true, std::memory_order_relaxed);
    return TRUE;
  }
  return FALSE;
}

std::optional<std::wstring> ReadEnvironment(const wchar_t* name) {
  std::size_t size = 0;
  if (_wgetenv_s(&size, nullptr, 0, name) != 0 || size == 0) {
    return std::nullopt;
  }
  std::wstring value(size, L'\0');
  if (_wgetenv_s(&size, value.data(), value.size(), name) != 0) {
    return std::nullopt;
  }
  value.resize(size - 1);
  return value;
}

struct Options {
  std::uint64_t meeting_number = 0;
  std::wstring display_name = L"Audio Listener";
  std::wstring passcode;
  std::wstring jwt;
  std::wstring zak;
  std::wstring obf_token;
};

void PrintUsage() {
  std::fputs(
      "Zoom Audio Listener " ZOOM_AUDIO_LISTENER_VERSION "\n\n"
      "Usage:\n"
      "  zoom_audio_listener.exe --meeting <number> [--name <display name>]\n\n"
      "Environment variables (tokens are intentionally not accepted as CLI args):\n"
      "  ZOOM_MEETING_SDK_JWT       Required Meeting SDK JWT\n"
      "  ZOOM_MEETING_PASSCODE      Meeting passcode, if required\n"
      "  ZOOM_MEETING_ZAK           Optional Zoom Access Key\n"
      "  ZOOM_MEETING_OBF_TOKEN     Optional On Behalf Of token\n",
      stdout);
  std::fflush(stdout);
}

Options ParseOptions(int argc, wchar_t** argv) {
  Options options;
  for (int index = 1; index < argc; ++index) {
    const std::wstring_view argument(argv[index]);
    if (argument == L"--help" || argument == L"-h") {
      PrintUsage();
      std::exit(EXIT_SUCCESS);
    }
    if ((argument == L"--meeting" || argument == L"--name") &&
        index + 1 >= argc) {
      throw std::runtime_error("Missing value for command-line option");
    }
    if (argument == L"--meeting") {
      const std::wstring value(argv[++index]);
      if (value.empty() ||
          !std::all_of(value.begin(), value.end(),
                       [](wchar_t character) {
                         return character >= L'0' && character <= L'9';
                       })) {
        throw std::runtime_error("Meeting number must contain digits only");
      }
      std::size_t parsed = 0;
      options.meeting_number = std::stoull(value, &parsed);
      if (parsed != value.size()) {
        throw std::runtime_error("Meeting number must contain digits only");
      }
    } else if (argument == L"--name") {
      options.display_name = argv[++index];
    } else {
      throw std::runtime_error("Unknown command-line option");
    }
  }

  if (const auto value = ReadEnvironment(L"ZOOM_MEETING_SDK_JWT")) {
    options.jwt = *value;
  }
  if (const auto value = ReadEnvironment(L"ZOOM_MEETING_PASSCODE")) {
    options.passcode = *value;
  }
  if (const auto value = ReadEnvironment(L"ZOOM_MEETING_ZAK")) {
    options.zak = *value;
  }
  if (const auto value = ReadEnvironment(L"ZOOM_MEETING_OBF_TOKEN")) {
    options.obf_token = *value;
  }

  if (options.meeting_number == 0) {
    throw std::runtime_error("--meeting is required");
  }
  if (options.jwt.empty()) {
    throw std::runtime_error("ZOOM_MEETING_SDK_JWT is required");
  }
  return options;
}

class ListenerApp;

class RawAudioDelegate final : public IZoomSDKAudioRawDataDelegate {
 public:
  explicit RawAudioDelegate(AudioLevelMeter& meter) : meter_(meter) {}

  void onMixedAudioRawDataReceived(AudioRawData* data) override {
    if (data == nullptr) {
      return;
    }
    sample_rate_.store(data->GetSampleRate(), std::memory_order_relaxed);
    channels_.store(data->GetChannelNum(), std::memory_order_relaxed);
    meter_.Consume(data->GetBuffer(), data->GetBufferLen());
  }

  void onOneWayAudioRawDataReceived(AudioRawData*, std::uint32_t) override {}
  void onShareAudioRawDataReceived(AudioRawData*, std::uint32_t) override {}
  void onOneWayInterpreterAudioRawDataReceived(AudioRawData*,
                                                const zchar_t*) override {}

  [[nodiscard]] unsigned int sample_rate() const noexcept {
    return sample_rate_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] unsigned int channels() const noexcept {
    return channels_.load(std::memory_order_relaxed);
  }

 private:
  AudioLevelMeter& meter_;
  std::atomic_uint sample_rate_{0};
  std::atomic_uint channels_{0};
};

class AuthDelegate final : public IAuthServiceEvent {
 public:
  explicit AuthDelegate(ListenerApp& app) : app_(app) {}
  void onAuthenticationReturn(AuthResult result) override;
  void onLoginReturnWithReason(LOGINSTATUS, IAccountInfo*, LoginFailReason) override {}
  void onLogout() override {}
  void onZoomIdentityExpired() override;
  void onZoomAuthIdentityExpired() override;
  void onNotificationServiceStatus(SDKNotificationServiceStatus,
                                   SDKNotificationServiceError) override {}

 private:
  ListenerApp& app_;
};

class MeetingDelegate final : public IMeetingServiceEvent {
 public:
  explicit MeetingDelegate(ListenerApp& app) : app_(app) {}
  void onMeetingStatusChanged(MeetingStatus status, int result = 0) override;
  void onMeetingStatisticsWarningNotification(StatisticsWarningType) override {}
  void onMeetingParameterNotification(const MeetingParameter*) override {}
  void onSuspendParticipantsActivities() override {}
  void onAICompanionActiveChangeNotice(bool) override {}
  void onMeetingTopicChanged(const zchar_t*) override {}
  void onMeetingFullToWatchLiveStream(const zchar_t*) override {}
  void onUserNetworkStatusChanged(MeetingComponentType, ConnectionQuality,
                                  unsigned int, bool) override {}
  void onAppSignalPanelUpdated(IMeetingAppSignalHandler*) override {}

 private:
  ListenerApp& app_;
};

class RecordingDelegate final : public IMeetingRecordingCtrlEvent {
 public:
  explicit RecordingDelegate(ListenerApp& app) : app_(app) {}
  void onRecordingStatus(RecordingStatus) override {}
  void onCloudRecordingStatus(RecordingStatus) override {}
  void onRecordPrivilegeChanged(bool can_record) override;
  void onLocalRecordingPrivilegeRequestStatus(RequestLocalRecordingStatus status) override;
  void onRequestCloudRecordingResponse(RequestStartCloudRecordingStatus) override {}
  void onLocalRecordingPrivilegeRequested(IRequestLocalRecordingPrivilegeHandler*) override {}
  void onStartCloudRecordingRequested(IRequestStartCloudRecordingHandler*) override {}
  void onRecording2MP4Done(bool, int, const zchar_t*) override {}
  void onRecording2MP4Processing(int) override {}
  void onCustomizedLocalRecordingSourceNotification(
      ICustomizedLocalRecordingLayoutHelper*) override {}
  void onCloudRecordingStorageFull(time_t) override {}
  void onEnableAndStartSmartRecordingRequested(
      IRequestEnableAndStartSmartRecordingHandler*) override {}
  void onSmartRecordingEnableActionCallback(
      ISmartRecordingEnableActionHandler*) override {}

 private:
  ListenerApp& app_;
};

class ListenerApp {
 public:
  explicit ListenerApp(Options options)
      : options_(std::move(options)),
        raw_audio_delegate_(meter_),
        auth_delegate_(*this),
        meeting_delegate_(*this),
        recording_delegate_(*this) {}

  ~ListenerApp() { Shutdown(); }

  int Run() {
    SetConsoleCtrlHandler(ConsoleHandler, TRUE);

    InitParam init;
    init.strWebDomain = L"https://zoom.us";
    init.enableLogByDefault = true;
    init.rawdataOpts.audioRawdataMemoryMode = ZoomSDKRawDataMemoryModeStack;
    init.obConfigOpts.optionalFeatures = ENABLE_CUSTOMIZED_UI_FLAG;
    Check(InitSDK(init), "InitSDK");
    sdk_initialized_ = true;

    Check(CreateMeetingService(&meeting_service_), "CreateMeetingService");
    Check(meeting_service_->SetEvent(&meeting_delegate_), "MeetingService::SetEvent");
    Check(CreateAuthService(&auth_service_), "CreateAuthService");
    Check(auth_service_->SetEvent(&auth_delegate_), "AuthService::SetEvent");

    AuthContext context{};
    context.jwt_token = options_.jwt.c_str();
    Check(auth_service_->SDKAuth(context), "SDKAuth");
    std::cout << "Authenticating with Zoom...\n";

    auto next_report = std::chrono::steady_clock::now() + 5s;
    while (!finished_.load(std::memory_order_relaxed) &&
           !g_interrupt_requested.load(std::memory_order_relaxed)) {
      MSG message;
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
          finished_.store(true, std::memory_order_relaxed);
          break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }

      if (std::chrono::steady_clock::now() >= next_report) {
        ReportAudio();
        next_report += 5s;
      }
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
    }

    if (g_interrupt_requested.load(std::memory_order_relaxed)) {
      std::cout << "Stopping on console interrupt...\n";
    }
    return exit_code_.load(std::memory_order_relaxed);
  }

  void OnAuthenticated(AuthResult result) {
    if (result != AUTHRET_SUCCESS) {
      std::cerr << "Zoom SDK authentication failed (AuthResult "
                << static_cast<int>(result) << ").\n";
      Fail();
      return;
    }

    JoinParam join;
    join.userType = SDK_UT_WITHOUT_LOGIN;
    auto& guest = join.param.withoutloginuserJoin;
    guest.meetingNumber = options_.meeting_number;
    guest.userName = options_.display_name.c_str();
    guest.psw = options_.passcode.c_str();
    guest.userZAK = options_.zak.empty() ? nullptr : options_.zak.c_str();
    guest.onBehalfToken =
        options_.obf_token.empty() ? nullptr : options_.obf_token.c_str();
    guest.isVideoOff = true;
    guest.isAudioOff = false;
    guest.isMyVoiceInMix = false;
    guest.isAudioRawDataStereo = false;
    guest.eAudioRawdataSamplingRate = AudioRawdataSamplingRate_32K;

    const SDKError error = meeting_service_->Join(join);
    if (error != SDKERR_SUCCESS) {
      std::cerr << "Could not start joining (SDKError " << static_cast<int>(error)
                << ").\n";
      Fail();
      return;
    }
    std::cout << "Joining meeting " << options_.meeting_number << "...\n";
  }

  void OnMeetingStatus(MeetingStatus status, int result) {
    std::cout << "Meeting status: " << static_cast<int>(status) << "\n";
    if (status == MEETING_STATUS_INMEETING) {
      OnInMeeting();
    } else if (status == MEETING_STATUS_FAILED) {
      std::cerr << "Joining failed (MeetingFailCode " << result << ").\n";
      Fail();
    } else if (status == MEETING_STATUS_ENDED) {
      std::cout << "Meeting ended.\n";
      finished_.store(true, std::memory_order_relaxed);
    }
  }

  void TryStartListening() {
    if (listening_.load(std::memory_order_relaxed) || recording_controller_ == nullptr) {
      return;
    }

    const SDKError permission = recording_controller_->CanStartRawRecording();
    if (permission != SDKERR_SUCCESS) {
      std::cout << "Waiting for the host to grant local-recording permission...\n";
      const SDKError requested = recording_controller_->RequestLocalRecordingPrivilege();
      if (requested != SDKERR_SUCCESS) {
        std::cerr << "Could not request recording permission (SDKError "
                  << static_cast<int>(requested) << ").\n";
      }
      return;
    }

    SDKError error = recording_controller_->StartRawRecording();
    if (error != SDKERR_SUCCESS) {
      std::cerr << "StartRawRecording failed (SDKError " << static_cast<int>(error)
                << ").\n";
      return;
    }

    audio_helper_ = GetAudioRawdataHelper();
    if (audio_helper_ == nullptr) {
      std::cerr << "Zoom did not provide the raw-audio helper.\n";
      recording_controller_->StopRawRecording();
      return;
    }
    error = audio_helper_->subscribe(&raw_audio_delegate_);
    if (error != SDKERR_SUCCESS) {
      std::cerr << "Raw-audio subscription failed (SDKError "
                << static_cast<int>(error) << ").\n";
      recording_controller_->StopRawRecording();
      audio_helper_ = nullptr;
      return;
    }

    listening_.store(true, std::memory_order_relaxed);
    std::cout << "Listening to mixed meeting audio; no audio is being saved.\n";
  }

  void OnRecordingPrivilege(bool can_record) {
    if (can_record) {
      std::cout << "Recording permission granted.\n";
      TryStartListening();
    } else {
      std::cout << "Recording permission revoked.\n";
      StopListening();
    }
  }

  void OnRecordingRequestStatus(RequestLocalRecordingStatus status) {
    std::cout << "Recording permission request status: "
              << static_cast<int>(status) << "\n";
  }

  void CredentialsExpired() {
    std::cerr << "Zoom credentials expired; generate a new token.\n";
    Fail();
  }

 private:
  static void Check(SDKError error, const char* operation) {
    if (error != SDKERR_SUCCESS) {
      throw std::runtime_error(std::string(operation) + " failed with SDKError " +
                               std::to_string(static_cast<int>(error)));
    }
  }

  void OnInMeeting() {
    auto* participants = meeting_service_->GetMeetingParticipantsController();
    auto* audio = meeting_service_->GetMeetingAudioController();
    if (participants != nullptr && audio != nullptr) {
      const SDKError join_audio_result = audio->JoinVoip();
      if (join_audio_result != SDKERR_SUCCESS) {
        std::cerr << "Warning: joining computer audio returned SDKError "
                  << static_cast<int>(join_audio_result) << ".\n";
      }
      if (IUserInfo* self = participants->GetMySelfUser(); self != nullptr) {
        const SDKError mute_result = audio->MuteAudio(self->GetUserID());
        if (mute_result != SDKERR_SUCCESS) {
          std::cerr << "Warning: could not confirm the bot microphone is muted "
                    << "(SDKError " << static_cast<int>(mute_result) << ").\n";
        }
      }
    }

    recording_controller_ = meeting_service_->GetMeetingRecordingController();
    if (recording_controller_ == nullptr) {
      std::cerr << "Zoom did not provide the recording controller.\n";
      Fail();
      return;
    }
    const SDKError event_result =
        recording_controller_->SetEvent(&recording_delegate_);
    if (event_result != SDKERR_SUCCESS) {
      std::cerr << "Could not register the recording callback (SDKError "
                << static_cast<int>(event_result) << ").\n";
      Fail();
      return;
    }
    TryStartListening();
  }

  void ReportAudio() const {
    if (!listening_.load(std::memory_order_relaxed)) {
      return;
    }
    const auto snapshot = meter_.Snapshot();
    std::cout << "audio: " << raw_audio_delegate_.sample_rate() << " Hz, "
              << raw_audio_delegate_.channels() << " channel(s), "
              << snapshot.frames << " frames, " << snapshot.bytes
              << " bytes, RMS " << std::fixed << std::setprecision(4)
              << snapshot.rms << "\n";
  }

  void StopListening() {
    if (!listening_.exchange(false, std::memory_order_relaxed)) {
      return;
    }
    if (audio_helper_ != nullptr) {
      audio_helper_->unSubscribe();
      audio_helper_ = nullptr;
    }
    if (recording_controller_ != nullptr) {
      recording_controller_->StopRawRecording();
    }
  }

  void Fail() {
    exit_code_.store(EXIT_FAILURE, std::memory_order_relaxed);
    finished_.store(true, std::memory_order_relaxed);
  }

  void Shutdown() noexcept {
    StopListening();
    if (meeting_service_ != nullptr) {
      if (meeting_service_->GetMeetingStatus() == MEETING_STATUS_INMEETING) {
        meeting_service_->Leave(LEAVE_MEETING);
      }
      meeting_service_->SetEvent(nullptr);
      DestroyMeetingService(meeting_service_);
      meeting_service_ = nullptr;
    }
    if (auth_service_ != nullptr) {
      auth_service_->SetEvent(nullptr);
      DestroyAuthService(auth_service_);
      auth_service_ = nullptr;
    }
    if (sdk_initialized_) {
      CleanUPSDK();
      sdk_initialized_ = false;
    }
  }

  Options options_;
  AudioLevelMeter meter_;
  RawAudioDelegate raw_audio_delegate_;
  AuthDelegate auth_delegate_;
  MeetingDelegate meeting_delegate_;
  RecordingDelegate recording_delegate_;
  IMeetingService* meeting_service_ = nullptr;
  IAuthService* auth_service_ = nullptr;
  IMeetingRecordingController* recording_controller_ = nullptr;
  IZoomSDKAudioRawDataHelper* audio_helper_ = nullptr;
  std::atomic_bool listening_{false};
  std::atomic_bool finished_{false};
  std::atomic_int exit_code_{EXIT_SUCCESS};
  bool sdk_initialized_ = false;
};

void AuthDelegate::onAuthenticationReturn(AuthResult result) {
  app_.OnAuthenticated(result);
}

void AuthDelegate::onZoomIdentityExpired() { app_.CredentialsExpired(); }
void AuthDelegate::onZoomAuthIdentityExpired() { app_.CredentialsExpired(); }

void MeetingDelegate::onMeetingStatusChanged(MeetingStatus status, int result) {
  app_.OnMeetingStatus(status, result);
}

void RecordingDelegate::onRecordPrivilegeChanged(bool can_record) {
  app_.OnRecordingPrivilege(can_record);
}

void RecordingDelegate::onLocalRecordingPrivilegeRequestStatus(
    RequestLocalRecordingStatus status) {
  app_.OnRecordingRequestStatus(status);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  try {
    ListenerApp app(ParseOptions(argc, argv));
    return app.Run();
  } catch (const std::exception& error) {
    std::cerr << "Error: " << error.what() << "\n\n";
    PrintUsage();
    return EXIT_FAILURE;
  }
}

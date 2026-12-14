#include <cstdint>
#include <cstdio>
#include <string>
#include <atomic>
#include <csignal>
# include <sched.h>
# define SCHED_RESET_ON_FORK 0x40000000

#include "CarlaBackend.h"
#include "CarlaPluginUI.hpp"
#include "carla_host.hpp"
#include "CarlaBackendUtils.hpp"
#include "extra/Sleep.hpp"

#include "SDL.h"
#include "SDL_syswm.h"

//---------------------------------------------------------------------------------------------------------------------
// Signal handler

static CarlaHost host;
static std::atomic<bool> terminate{false};

static void signalHandler(const int sig)
{
  switch (sig)
  {
    case SIGINT:
    case SIGTERM:
      terminate = true;
      if (host.handle != nullptr)
        host.SignalTerminate();
      break;
    case SIGUSR1:
      if (host.handle != nullptr)
        host.SignalSave();
      break;
  }
}

void setUpSignals()
{
  struct sigaction sig;
  carla_zeroStruct(sig);
  sig.sa_handler = signalHandler;
  sig.sa_flags   = SA_RESTART;
  sigemptyset(&sig.sa_mask);
  sigaction(SIGTERM, &sig, nullptr);
  sigaction(SIGINT, &sig, nullptr);
  sigaction(SIGUSR1, &sig, nullptr);
}


static void _engineCallback(void* const ptr, const EngineCallbackOpcode action, uint pluginId, int value1, int value2, int value3, float valuef, const char* const valueStr)
{
  // carla_stdout("_engineCallback(%p, %i:%s, %u, %i, %i, %i, %f, %s)",
  //                ptr, action, EngineCallbackOpcode2Str(action), pluginId, value1, value2, value3, valuef, valueStr);

  CarlaHost* const host = (CarlaHost*)(ptr);
  CARLA_SAFE_ASSERT_RETURN(host != nullptr,);

  switch (action)
  {
    case ENGINE_CALLBACK_ENGINE_STARTED:
      host->processMode   = static_cast<EngineProcessMode>(value1);
      host->transportMode = static_cast<EngineTransportMode>(value2);
      break;
    case ENGINE_CALLBACK_PROCESS_MODE_CHANGED:
      host->processMode   = static_cast<EngineProcessMode>(value1);
      break;
    case ENGINE_CALLBACK_TRANSPORT_MODE_CHANGED:
      host->transportMode  = static_cast<EngineTransportMode>(value1);
      host->transportExtra = valueStr;
      break;
    default:
      break;
  }

  // TODO
  switch (action)
  {
    case ENGINE_CALLBACK_ENGINE_STARTED:
      CARLA_SAFE_ASSERT_INT_RETURN(value3 >= 0, value3,);
      host->EngineStartedCallback(pluginId, value1, value2, static_cast<uint>(value3), valuef, valueStr);
      break;
    case ENGINE_CALLBACK_ENGINE_STOPPED:
      host->EngineStoppedCallback();
      break;

    // FIXME
    default:
      break;
  }
}

static const char* _fileCallback(void*, const FileCallbackOpcode action, const bool isDir, const char* const title, const char* const filter)
{
  const char* fileRet = "";
  return fileRet;
}

class WindowCallbacks : public CarlaPluginUI::Callback {
public:
    bool requestClose = false;
    void handlePluginUIClosed() override {
        printf("handlePluginUIClosed\n");
        requestClose = true;
    }
    void handlePluginUIResized(uint width, uint height) override {
        printf("handlePluginUIResized\n");
    }
};

int main(int argc, char const *argv[])
{
  // if (argc < 2)
  // {
  //   carla_stdout("Please provide .carxp file! Exiting.");
  //   std::exit(1);
  // }

  const std::string libFolder(carla_get_library_folder());

  carla_stdout("Carla %s started, status:", CARLA_VERSION_STRING);
  carla_stdout("  Binary dir:     %s", libFolder.c_str());
  carla_stdout("  Resources dir:  %s", libFolder.c_str());

  host.isControl = false;
  host.isPlugin  = false;

  setUpSignals();

  // reset scheduler to normal mode
  struct sched_param sparam;
  carla_zeroStruct(sparam);
  sched_setscheduler(0, SCHED_OTHER|SCHED_RESET_ON_FORK, &sparam);

  // try niceness first, if it fails, try SCHED_RR
  if (nice(-5) < 0)
  {
      sparam.sched_priority = (sched_get_priority_max(SCHED_RR) + sched_get_priority_min(SCHED_RR*7)) / 8;

      if (sparam.sched_priority > 0)
      {
          if (sched_setscheduler(0, SCHED_RR|SCHED_RESET_ON_FORK, &sparam) < 0)
          {
              String error(std::strerror(errno));
              carla_stderr("Failed to set high priority, error %i: %s", errno, error.buffer());
          }
      }
  }

  host.handle = carla_standalone_host_init();

  carla_set_engine_callback(host.handle, _engineCallback, &host);
  carla_set_file_callback(host.handle, _fileCallback, nullptr);

  // carla_set_engine_option(host.handle, ENGINE_OPTION_PATH_BINARIES, 0, "/mnt/DATA/Programmation/Carla/bin");
  // carla_set_engine_option(host.handle, ENGINE_OPTION_PATH_RESOURCES, 0, "/mnt/DATA/Programmation/Carla/bin/resources");

  loadHostSettings(host);
  // setHostSettings(host);
  auto audioDriver = setEngineSettings(host);

  if (! carla_engine_init(host.handle, audioDriver.c_str(), "Carla"))
  {
    carla_stdout("Engine failed to initialize, possible reasons:\n%s", carla_get_last_error(host.handle));
  }

  carla_set_engine_option(host.handle,
                                        CARLA_BACKEND_NAMESPACE::ENGINE_OPTION_FRONTEND_UI_SCALE,
                                        static_cast<int>(1.0*1000+0.5),
                                        nullptr);

  // std::string projectFile(argv[1]);
  // if (! carla_load_project(host.handle, projectFile.c_str()))
  // {
  //   carla_stdout("Failed to load selected project file, possible reasons:\n%s", carla_get_last_error(host.handle));
  //   carla_engine_close(host.handle);
  //   std::exit(1);
  // }
  int64_t uniqueId = 0;
  if (carla_add_plugin(host.handle, CarlaBackend::BINARY_POSIX64,
                       CarlaBackend::PLUGIN_LV2, "(none)", nullptr,
                       "https://github.com/asb2m10/dexed", uniqueId, nullptr,
                       CARLA_BACKEND_NAMESPACE::PLUGIN_OPTIONS_NULL)) {
    printf("Plugin instantiated\n");
  }

  const CarlaPluginInfo* const pluginInfo = carla_get_plugin_info(host.handle, 0);
  bool hasCustomUI = pluginInfo->hints & CARLA_BACKEND_NAMESPACE::PLUGIN_HAS_CUSTOM_UI;

  WindowCallbacks mcb;
  CarlaPluginUI* win = CarlaPluginUI::newX11(&mcb, 0, true, true, true);
  win->setTitle("Plugin UI");
  win->setSize(1280, 640, true, true);
  
  //-----------------------------------------------------------------------------------------------------------------
  // Idle
  
  carla_stdout("Carla ready!");
  
  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Surface *surface;
  SDL_Event event;

  SDL_SetHint(SDL_HINT_VIDEODRIVER, "x11");
  if (SDL_Init(SDL_INIT_VIDEO) < 0) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Couldn't initialize SDL: %s", SDL_GetError());
      return 3;
    }
    printf("SDL INIT OK DRIVER = %s\n", SDL_GetCurrentVideoDriver());
  if (SDL_CreateWindowAndRenderer(1024, 768, SDL_WINDOW_RESIZABLE, &window, &renderer)) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Couldn't create window and renderer: %s", SDL_GetError());
      return 3;
  }
  SDL_SysWMinfo info;
  SDL_VERSION(&info.version);
  if (SDL_GetWindowWMInfo(window,&info)) {
    printf("X11 WINDOW OKAY %lu\n", info.info.x11.window);
  }
  
  int ret = XReparentWindow(info.info.x11.display, (Window)win->getPtr(), info.info.x11.window, 0, 0);
  XSync(info.info.x11.display, False);
  
  carla_embed_custom_ui(host.handle, 0, win->getPtr());
  win->show();

  while (carla_is_engine_running(host.handle) && ! terminate && ! mcb.requestClose)
  {
    carla_engine_idle(host.handle);
    win->idle();
    d_msleep(3); // 30 Hz
    SDL_PollEvent(&event);
    if (event.type == SDL_QUIT) {
        break;
    }
    SDL_SetRenderDrawColor(renderer, 0x00, 0x3e, 0x22, 0x00);
    SDL_RenderClear(renderer);
    SDL_RenderPresent(renderer);
  }
  win->hide();
  //-----------------------------------------------------------------------------------------------------------------
  // Stop

  carla_engine_close(host.handle);
  delete win;

  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);

  SDL_Quit();

  std::exit(0);
}

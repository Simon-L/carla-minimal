#include "CarlaUtils.h"
#include "DistrhoUtils.hpp"
#include "extra/Time.hpp"
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <atomic>
#include <csignal>
# include <sched.h>
#include <vector>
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
static CarlaHost* gHost;
static std::atomic<bool> terminate{false};

static void signalHandler(const int sig)
{
  switch (sig)
  {
    case SIGINT:
    case SIGTERM:
      terminate = true;
      if ((gHost != nullptr) && (gHost->handle != nullptr))
        gHost->SignalTerminate();
      break;
    case SIGUSR1:
      if ((gHost != nullptr) && (gHost->handle != nullptr))
        gHost->SignalSave();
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
      terminate = true;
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

struct Carla {
  CarlaHost host;

  Carla() {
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

    std::string projectFile("/home/xox/Programmation/carla-minimal/project.carxp");
    if (! carla_load_project(host.handle, projectFile.c_str()))
    {
      carla_stdout("Failed to load selected project file, possible reasons:\n%s", carla_get_last_error(host.handle));
      carla_engine_close(host.handle);
      std::exit(1);
    }
    // int64_t uniqueId = 0;
    // if (carla_add_plugin(host.handle, CarlaBackend::BINARY_POSIX64,
    //                     CarlaBackend::PLUGIN_LV2, "(none)", nullptr,
    //                     "https://distrho.kx.studio/plugins/oneknob#BrickWallLimiter", uniqueId, nullptr,
    //                     CARLA_BACKEND_NAMESPACE::PLUGIN_OPTIONS_NULL)) {
    //   printf("Plugin instantiated\n");
    // }

    // const CarlaPluginInfo* const pluginInfo = carla_get_plugin_info(host.handle, 0);
    // bool hasCustomUI = pluginInfo->hints & CARLA_BACKEND_NAMESPACE::PLUGIN_HAS_CUSTOM_UI;

    // carla_set_active(host.handle, 0, true);
    // carla_set_engine_option(host.handle, CARLA_BACKEND_NAMESPACE::ENGINE_OPTION_PLUGINS_ARE_STANDALONE, 1, nullptr);

    carla_stdout("Carla ready!");
  }

  void quit() {
    printf("Carla ~\n");
    carla_engine_close(host.handle);
  }

  void embedPlugin(uint pluginId, void* win) {
    carla_embed_custom_ui(host.handle, pluginId, win);
  }

};

struct SDLHost {
  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Surface *surface;
  Display *display;
  SDL_Event event;
  SDL_SysWMinfo info;

  WindowCallbacks mcb;

  std::vector<std::pair<uint, CarlaPluginUI*>> windows;

  SDLHost() {
    SDL_SetHint(SDL_HINT_VIDEODRIVER, "x11");
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Couldn't initialize SDL: %s", SDL_GetError());
        return;
    }
    printf("SDL INIT OK DRIVER = %s\n", SDL_GetCurrentVideoDriver());
    if (SDL_CreateWindowAndRenderer(640, 480, SDL_WINDOW_RESIZABLE, &window, &renderer)) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Couldn't create window and renderer: %s", SDL_GetError());
      return;
    }
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(window,&info)) {
      display = info.info.x11.display;
      printf("X11 WINDOW OKAY %lu\n", info.info.x11.window);
    }
  }

  void quit(bool reparent = true) {
    for (auto &w : windows) {
      w.second->hide();
      d_msleep(30);
      XSync(info.info.x11.display, False);
      delete w.second;
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);

    SDL_Quit();
  }

  void newPluginWindow(uint pluginId, bool reparent = true) {
    CarlaPluginUI* win = CarlaPluginUI::newX11(&mcb, 0, true, true, true);
    windows.push_back(std::make_pair(pluginId, win));
    
    win->setTitle("Plugin UI");
    if (reparent) {
      int ret = XReparentWindow(info.info.x11.display, (Window)win->getPtr(), info.info.x11.window, 0, 0);
      XSync(info.info.x11.display, False);
      d_stdout("reparented -> %d", ret);
    }
    win->setSize(640, 480, true, true);
  }

  CarlaPluginUI* getWindow(uint pluginId) {
    for (auto &w : windows) {
      if (w.first == pluginId) {
        return w.second;
      }
    }
    return nullptr;
  }

  void showPlugin(uint pluginId) {
    for (auto &w : windows) {
      if (w.first == pluginId) {
        w.second->show();
        d_stdout("shown %d", pluginId);
        return;
      }
    }
  }

  void hidePlugin(uint pluginId) {
    for (auto &w : windows) {
      if (w.first == pluginId) {
        w.second->hide();
        d_stdout("hid %d", pluginId);
        return;
      }
    }
  }

  void gui() {
    SDL_PollEvent(&event);
    if (event.type == SDL_QUIT) {
        terminate = true;
        return;
    }
    SDL_SetRenderDrawColor(renderer, 0x00, 0x00, 0x00, 0x00);
    SDL_RenderClear(renderer);
    SDL_RenderPresent(renderer);
    for (auto &w : windows) {
      w.second->idle();
    }
  }
};

int main(int argc, char const *argv[])
{
  std::unique_ptr<Carla> c;
  c = std::make_unique<Carla>();
  SDLHost h;
  gHost = &(c->host);
  uint32_t last_engine_idle = d_gettime_ms();
  h.newPluginWindow(0);
  c->embedPlugin(0, h.getWindow(0)->getPtr());
  h.showPlugin(0);
  
  while (carla_is_engine_running(gHost->handle) && ! terminate)
  {
    h.gui();
    if (((float)(d_gettime_ms() - last_engine_idle) > 1.0/30.0) && ! terminate) {
      carla_engine_idle(gHost->handle);
      last_engine_idle = d_gettime_ms();
    }
  }
  carla_engine_idle(gHost->handle);

  c->quit();
  d_stdout("carla quit done");
  c.reset();
  h.quit();
  d_stdout("sdl quit done");

  std::exit(0);
}

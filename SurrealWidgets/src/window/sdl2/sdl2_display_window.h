#pragma once

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <surrealwidgets/window/window.h>
#include <surrealwidgets/window/sdlnativehandle.h>
#include <SDL2/SDL.h>

class SDL2DisplayWindow : public DisplayWindow
{
public:
	SDL2DisplayWindow(DisplayWindowHost* windowHost, WidgetType type, SDL2DisplayWindow* owner, RenderAPI renderAPI, double uiscale);
	~SDL2DisplayWindow();

	void SetWindowTitle(const std::string& text) override;
	void SetWindowIcon(const std::vector<std::shared_ptr<Image>>& images) override;
	void SetClientFrame(const Rect& box) override;
	void Show() override;
	void ShowFullscreen() override;
	void ShowMaximized() override;
	void ShowMinimized() override;
	void ShowNormal() override;
	void SetWindowResizable(bool enable) override;
	void SetWindowMinSize(int width, int height) override;
	void SetWindowMaxSize(int width, int height) override;
	bool IsWindowFullscreen() override;
	void Hide() override;
	void Activate() override;
	void ShowCursor(bool enable) override;
	void LockKeyboard() override;
	void UnlockKeyboard() override;
	void LockCursor() override;
	void UnlockCursor() override;
	void CaptureMouse() override;
	void ReleaseMouseCapture() override;
	void Update() override;
	bool GetKeyState(InputKey key) override;
	void SetCursor(StandardCursor cursor, std::shared_ptr<CustomCursor> custom) override;

	Rect GetClientFrame() const override;
	Size GetClientSize() const override;
	int GetPixelWidth() const override;
	int GetPixelHeight() const override;
	int GetSurfacePixelWidth() const override;
	int GetSurfacePixelHeight() const override;
	double GetDpiScale() const override;

	void PresentBitmap(int width, int height, const uint32_t* pixels) override;

	void SetBorderColor(uint32_t rgba8) override;
	void SetCaptionColor(uint32_t rgba8) override;
	void SetCaptionTextColor(uint32_t rgba8) override;

	std::string GetClipboardText() override;
	void SetClipboardText(const std::string& text) override;

	Point MapFromGlobal(const Point& pos) const override;
	Point MapToGlobal(const Point& pos) const override;

	void* GetNativeHandle() override { return &Handle; }

	std::vector<std::string> GetVulkanInstanceExtensions() override;
	VkSurfaceKHR CreateVulkanSurface(VkInstance instance) override;

	static void DispatchEvent(const SDL_Event& event);
	static SDL2DisplayWindow* FindEventWindow(const SDL_Event& event);

	void OnWindowEvent(const SDL_WindowEvent& event);
	void OnTextInput(const SDL_TextInputEvent& event);
	void OnKeyUp(const SDL_KeyboardEvent& event);
	void OnKeyDown(const SDL_KeyboardEvent& event);
	void OnMouseButtonUp(const SDL_MouseButtonEvent& event);
	void OnMouseButtonDown(const SDL_MouseButtonEvent& event);
	void OnMouseWheel(const SDL_MouseWheelEvent& event);
	void OnMouseMotion(const SDL_MouseMotionEvent& event);
	void OnFingerDown(const SDL_TouchFingerEvent& event);
	void OnFingerUp(const SDL_TouchFingerEvent& event);
	void OnFingerMotion(const SDL_TouchFingerEvent& event);
	void OnJoyButtonUp(const SDL_ControllerButtonEvent& event);
	void OnJoyButtonDown(const SDL_ControllerButtonEvent& event);
	void OnPaintEvent();
	static void OnTimerEvent(const SDL_UserEvent& event);

	InputKey GetMouseButtonKey(const SDL_MouseButtonEvent& event);

	static InputKey ScancodeToInputKey(SDL_Scancode keycode);
	static InputKey GameControllerButtonToInputKey(SDL_GameControllerButton button);
	static SDL_Scancode InputKeyToScancode(InputKey inputkey);

	// On Android the game image is letterboxed inside the real surface
	// (see GLRenderDevice::Unlock). A touch anywhere on the screen must be
	// shifted/scaled by that same present rect, otherwise a tap on the
	// visible start arrow lands on DELETE in game coordinates.
	Point SurfaceToGamePoint(double px, double py) const
	{
		int surfaceW = GetSurfacePixelWidth();
		int surfaceH = GetSurfacePixelHeight();
		int winW = 0, winH = 0;
		SDL_GetWindowSize(Handle.window, &winW, &winH);
		double uiscale = GetDpiScale();
		if (uiscale <= 0) uiscale = 1.0;
		double gameW = winW / uiscale;
		double gameH = winH / uiscale;
		if (surfaceW <= 0 || surfaceH <= 0 || gameW <= 0 || gameH <= 0)
			return Point(gameW > 0 ? px : 0, gameH > 0 ? py : 0);

#if defined(__ANDROID__)
		// The engine now renders at the real landscape surface size, so the
		// game point is 1:1 with the surface pixel. Only swap portrait
		// surfaces (pre-rotation) into landscape, the same swap GL does.
		{
			double sw = surfaceW;
			double sh = surfaceH;
			double x = px;
			double y = py;
			if (sw < sh)
			{
				double t = sw;
				sw = sh;
				sh = t;
				double tx = x;
				x = y;
				y = tx;
			}
			x = std::max(0.0, std::min(sw, x));
			y = std::max(0.0, std::min(sh, y));
			return Point(x, y);
		}
#endif

		double scale = std::min(surfaceW / gameW, surfaceH / gameH);
		if (scale <= 0) return Point(0, 0);
		int presentW = std::max(1, (int)std::round(gameW * scale));
		int presentH = std::max(1, (int)std::round(gameH * scale));
		int presentX = (surfaceW - presentW) / 2;
		int presentY = (surfaceH - presentH) / 2;

		double gx = (px - presentX) / scale;
		double gy = (py - presentY) / scale;
		gx = std::max(0.0, std::min(gameW, gx));
		gy = std::max(0.0, std::min(gameH, gy));
		return Point(gx, gy);
	}

	template<typename T>
	Point GetMousePos(const T& event)
	{
		double uiscale = GetDpiScale();
#if defined(__ANDROID__)
		// Mouse-style events on Android still arrive in surface pixels.
		return SurfaceToGamePoint(event.x, event.y);
#else
		return Point(event.x / uiscale, event.y / uiscale);
#endif
	}

	Point GetFingerPos(const SDL_TouchFingerEvent& event)
	{
		// SDL finger x/y are 0..1 of the window. Mouse x/y are pixels.
#if defined(__ANDROID__)
		int surfaceW = GetSurfacePixelWidth();
		int surfaceH = GetSurfacePixelHeight();
		if (surfaceW > 0 && surfaceH > 0)
			return SurfaceToGamePoint(event.x * surfaceW, event.y * surfaceH);
#endif
		int w = 0, h = 0;
		SDL_GetWindowSize(Handle.window, &w, &h);
		double uiscale = GetDpiScale();
		return Point(event.x * w / uiscale, event.y * h / uiscale);
	}

	static void ProcessEvents();
	static void RunLoop();
	static void ExitLoop();

	static void* StartTimer(int timeoutMilliseconds, std::function<void()> onTimer);
	static void StopTimer(void* timerID);
	static Uint32 ExecTimer(Uint32 interval, void* id);

	DisplayWindowHost* WindowHost = nullptr;
	SDLNativeHandle Handle;
	SDL_Renderer* RendererHandle = nullptr;
	SDL_Texture* BackBufferTexture = nullptr;
	int BackBufferWidth = 0;
	int BackBufferHeight = 0;

	double UIScale = 1.0;

	bool CursorLocked = false;
	bool isFullscreen = false;

	static bool ExitRunLoop;
	static Uint32 PaintEventNumber;
	static std::unordered_map<int, SDL2DisplayWindow*> WindowList;

	static std::unordered_map<void *, void *> TimerHandles;
	static std::unordered_map<void *, std::function<void()>> Timers;
	static unsigned long TimerIDs;
	static Uint32 TimerEventNumber;
	
	SDL_GLContext m_GLContext = nullptr;

	void CreateGLContext() override;
	void MakeGLContextCurrent() override;
	bool SetGLSwapInterval(int interval) override;
	void SwapGLBuffers() override;
	GLFuncPtr GetGLProcAddress(const char* name) override;
};

// Cursor.cpp
// Lifecast

#include "Panel/Cursor.h"

#include "Core/Settings.h"
#include "Panel/ActorPanel.h"
#include "Panel/CursorSpeed.h"
#include "Panel/Panel.h"

#include <chrono>
#include <cmath>
#include <cstring>

namespace Lifecast::Panel::Cursor
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Learner = CursorSpeed::Learner;

		// A pair of events further apart than this is not one move.
		constexpr auto  kPairGap = std::chrono::milliseconds(250);
		constexpr float kEdge = 2.0f;

		enum class Route
		{
			kNone,
			kScale,  // A: the event's delta times the option
			kMove    // B: the DLL moves the game's cursor; the event's delta is zeroed
		};

		const char* RouteName(Route a_r)
		{
			return a_r == Route::kScale ? "A" : a_r == Route::kMove ? "B" : "none";
		}

		Route RouteFor(const char* a_backend)
		{
			if (std::strcmp(a_backend, "prisma") == 0) {
				return Route::kScale;
			}
			if (std::strcmp(a_backend, "magelight") == 0) {
				return Route::kMove;
			}
			return Route::kNone;
		}

		struct Pt
		{
			float x = 0.0f;
			float y = 0.0f;
		};

		bool AtEdge(const Pt& a_p, const RE::MenuCursor::RUNTIME_DATA& a_d)
		{
			return a_p.x <= kEdge || a_p.y <= kEdge || (a_d.screenWidthX > 0.0f && a_p.x >= a_d.screenWidthX - kEdge) ||
			       (a_d.screenWidthY > 0.0f && a_p.y >= a_d.screenWidthY - kEdge);
		}

		// ---- the engine's factor, learned off the page ---------------------

		Learner g_racemenu;  // RaceMenu open, the page not focused
		Learner g_menus;     // any other moment the cursor moves

		struct Prev
		{
			bool              valid = false;
			bool              racemenu = false;
			Pt                pos;
			bool              edge = false;
			std::int32_t      rawX = 0, rawY = 0;
			Clock::time_point at{};
		} g_off;

		double FieldsFactor(const RE::MenuCursor::RUNTIME_DATA& a_d)
		{
			const double f = static_cast<double>(a_d.defaultMouseSpeed) * static_cast<double>(a_d.cursorSensitivity);
			return f > 0.0 ? f : 1.0;
		}

		double EngineFactor(const RE::MenuCursor::RUNTIME_DATA& a_d, const char*& a_source, int& a_pairs)
		{
			if (g_racemenu.Ready()) {
				a_source = "racemenu";
				a_pairs = g_racemenu.Pairs();
				return g_racemenu.Value();
			}
			if (g_menus.Ready()) {
				a_source = "menus";
				a_pairs = g_menus.Pairs();
				return g_menus.Value();
			}
			a_source = "fields";
			a_pairs = 0;
			return FieldsFactor(a_d);
		}

		void Learn(const Pt& a_p, bool a_edge, bool a_racemenu, std::int32_t a_rawX, std::int32_t a_rawY, Clock::time_point a_now)
		{
			if (g_off.valid && g_off.racemenu == a_racemenu && !g_off.edge && !a_edge && a_now - g_off.at < kPairGap) {
				Learner&   l = a_racemenu ? g_racemenu : g_menus;
				const bool was = l.Ready();
				if (l.Add(a_p.x - g_off.pos.x, a_p.y - g_off.pos.y, g_off.rawX, g_off.rawY) && !was && l.Ready()) {
					spdlog::info("[cursor] engine {} ready: {:.3f} from {} pairs", a_racemenu ? "racemenu" : "menus", l.Value(),
						l.Pairs());
				}
			}
			g_off = Prev{ true, a_racemenu, a_p, a_edge, a_rawX, a_rawY, a_now };
		}

		// ---- a span of the page in focus -----------------------------------

		struct Span
		{
			bool              on = false;
			Route             route = Route::kNone;
			double            speed = CursorSpeed::kDefault;
			double            engine = 0.0;
			Clock::time_point start{};
			Clock::time_point lastAt{};
			std::uint64_t     events = 0, used = 0, zeroed = 0, foreign = 0;
			double            raw = 0.0, moved = 0.0;
			double            carryX = 0.0, carryY = 0.0;
			// route A: the event before (its position and raw delta, to see what the engine made of it)
			bool              prevValid = false;
			Pt                prevPos;
			bool              prevEdge = false;
			std::int32_t      prevRawX = 0, prevRawY = 0;
			// route B: where the DLL left the cursor
			bool              wroteValid = false;
			Pt                wrote;
		} g_span;

		double g_speed = CursorSpeed::kDefault;

		void EndSpan(const char* a_why)
		{
			if (!g_span.on) {
				return;
			}
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(g_span.lastAt - g_span.start).count();
			spdlog::info("[cursor] span end: why={} route={} speed={:.2f} ms={} events={} used={} raw={:.0f} moved={:.1f} ratio={:.4f} "
						 "expected={:.4f} zeroed={} foreign={}",
				a_why, RouteName(g_span.route), g_span.speed, ms, g_span.events, g_span.used, g_span.raw, g_span.moved,
				g_span.raw > 0.0 ? g_span.moved / g_span.raw : -1.0, g_span.engine * g_span.speed, g_span.zeroed, g_span.foreign);
			g_span = Span{};
		}

		void StartSpan(const RE::MenuCursor::RUNTIME_DATA& a_d, Clock::time_point a_now, bool a_racemenu, int (*a_sinkIndex)())
		{
			g_span = Span{};
			g_span.on = true;
			g_span.route = RouteFor(Panel::BackendName());
			g_speed = Core::Settings::CursorSpeed();
			g_span.speed = g_speed;
			const char* source = "fields";
			int         pairs = 0;
			g_span.engine = EngineFactor(a_d, source, pairs);
			g_span.start = a_now;
			g_span.lastAt = a_now;
			int count = 0;
			if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
				count = static_cast<int>(input->sinks.size());
			}
			spdlog::info("[cursor] focus on: backend={} route={} speed={:.2f} engine={:.3f} source={} pairs={} fields={:.3f}x{:.3f} "
						 "sink={}/{} racemenu={}",
				Panel::BackendName(), RouteName(g_span.route), g_span.speed, g_span.engine, source, pairs, a_d.defaultMouseSpeed,
				a_d.cursorSensitivity, a_sinkIndex ? a_sinkIndex() : -1, count, a_racemenu ? 1 : 0);
			// The sink was first when it was put there; a backend may have
			// prepended its own since. Put it back, outside this notification.
			ActorPanel::EnsureInputSinkFirst("cursor: the page took the focus");
		}

		// Route A: the event's delta times the option. The move the engine made of the
		// event before is measured here, at the first sink of this one.
		void Scale(RE::MouseMoveEvent* a_e, const Pt& a_p, bool a_edge, Clock::time_point a_now)
		{
			const std::int32_t rawX = a_e->mouseInputX;
			const std::int32_t rawY = a_e->mouseInputY;
			if (g_span.prevValid && !g_span.prevEdge && !a_edge && a_now - g_span.lastAt < kPairGap) {
				++g_span.used;
				g_span.raw += std::abs(g_span.prevRawX) + std::abs(g_span.prevRawY);
				g_span.moved += std::fabs(a_p.x - g_span.prevPos.x) + std::fabs(a_p.y - g_span.prevPos.y);
			}
			g_span.prevValid = true;
			g_span.prevPos = a_p;
			g_span.prevEdge = a_edge;
			g_span.prevRawX = rawX;
			g_span.prevRawY = rawY;
			if (g_span.route == Route::kScale && g_speed != CursorSpeed::kDefault) {
				a_e->mouseInputX = CursorSpeed::Scale(rawX, g_speed, g_span.carryX);
				a_e->mouseInputY = CursorSpeed::Scale(rawY, g_speed, g_span.carryY);
			}
		}

		// Route B: the DLL moves the game's cursor and the event carries no delta on.
		void Move(RE::MouseMoveEvent* a_e, RE::MenuCursor::RUNTIME_DATA& a_d, const Pt& a_p, bool a_edge)
		{
			const std::int32_t rawX = a_e->mouseInputX;
			const std::int32_t rawY = a_e->mouseInputY;
			if (g_span.wroteValid && (a_p.x != g_span.wrote.x || a_p.y != g_span.wrote.y)) {
				++g_span.foreign;
			}
			if (rawX == 0 && rawY == 0) {
				return;
			}
			const double k = g_span.engine * g_speed;
			const Pt     to{ CursorSpeed::Step(a_p.x, static_cast<double>(rawX) * k, a_d.screenWidthX),
                CursorSpeed::Step(a_p.y, static_cast<double>(rawY) * k, a_d.screenWidthY) };
			a_d.cursorPosX = to.x;
			a_d.cursorPosY = to.y;
			a_e->mouseInputX = 0;
			a_e->mouseInputY = 0;
			++g_span.zeroed;
			if (!a_edge && !AtEdge(to, a_d)) {
				++g_span.used;
				g_span.raw += std::abs(rawX) + std::abs(rawY);
				g_span.moved += std::fabs(to.x - a_p.x) + std::fabs(to.y - a_p.y);
			}
			g_span.wroteValid = true;
			g_span.wrote = to;
		}
	}

	void OnMouseMove(RE::MouseMoveEvent* a_event, int (*a_sinkIndex)())
	{
		if (!a_event) {
			return;
		}
		auto* cursor = RE::MenuCursor::GetSingleton();
		if (!cursor) {
			return;
		}
		auto&      d = cursor->GetRuntimeData();
		const Pt   p{ d.cursorPosX, d.cursorPosY };
		const bool edge = AtEdge(p, d);
		const auto now = Clock::now();
		auto*      ui = RE::UI::GetSingleton();
		const bool racemenu = ui && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);

		if (!(Panel::IsVisible() && Panel::IsFocused())) {
			EndSpan("focus-off");
			Learn(p, edge, racemenu, a_event->mouseInputX, a_event->mouseInputY, now);
			return;
		}
		g_off.valid = false;
		if (!g_span.on) {
			StartSpan(d, now, racemenu, a_sinkIndex);
		}
		++g_span.events;
		if (g_span.route == Route::kMove) {
			Move(a_event, d, p, edge);
		} else {
			Scale(a_event, p, edge, now);
		}
		g_span.lastAt = now;
	}

	void SpeedChanged(double a_from, double a_to)
	{
		g_speed = a_to;
		const bool on = g_span.on;
		const auto route = g_span.route;
		const auto engine = g_span.engine;
		spdlog::info("[cursor] speed: {:.2f} -> {:.2f} (route {}, backend {})", a_from, a_to, RouteName(on ? route : RouteFor(Panel::BackendName())),
			Panel::BackendName());
		if (on) {
			// What was measured so far was at the old value: close it, and go on at the new one.
			const auto start = Clock::now();
			EndSpan("speed");
			g_span.on = true;
			g_span.route = route;
			g_span.engine = engine;
			g_span.speed = a_to;
			g_span.start = start;
			g_span.lastAt = start;
		}
	}
}

// NpcPutBack.h
// Lifecast
//
// The order an NPC's edit is put back in after a load, and who may look at it
// meanwhile (D452). The head is built twice, without its shape and with it, and
// a job left for the per-frame work reads each one. That work can come in the
// middle of a load, on another thread or from within what the game was asked
// for: a job is handed over whole, once all of that is done, and nothing of it
// is looked at while somebody else is at it.
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace Lifecast::Edit::NpcPutBack
{
	// One at a time, by thread and by call: the per-frame work goes away when
	// somebody is in, on another thread or further up its own; a load waits for
	// the per-frame work to end. No lock is held while the game is asked for
	// something.
	class Gate
	{
	public:
		bool TryEnter()
		{
			std::scoped_lock lock(_lock);
			if (_in > 0) {
				return false;
			}
			_in = 1;
			_owner = std::this_thread::get_id();
			return true;
		}

		// Returns false when the one in did not leave in time: the caller goes on
		// anyway, and is counted in.
		bool Enter(std::chrono::milliseconds a_most)
		{
			std::unique_lock lock(_lock);
			const auto       me = std::this_thread::get_id();
			const bool free = (_in > 0 && _owner == me) || _left.wait_for(lock, a_most, [this]() { return _in == 0; });
			if (++_in == 1) {
				_owner = me;
			}
			return free;
		}

		void Leave()
		{
			{
				std::scoped_lock lock(_lock);
				if (--_in == 0) {
					_owner = {};
				}
			}
			_left.notify_all();
		}

	private:
		std::mutex              _lock;
		std::condition_variable _left;
		int                     _in{ 0 };
		std::thread::id         _owner{};
	};

	// Builds the head once and hands the job that reads it over, whole: the head
	// from before, the pieces to wait for, and the preset that goes on after it.
	// Returns whether RaceMenu took the text. A text that was to be followed by
	// another and was not taken leaves no job.
	template <class Engine>
	bool Build(Engine& a_engine, const std::string& a_text, std::string a_then)
	{
		auto       job = a_engine.Before();
		const bool taken = a_engine.Load(a_text);
		if (!taken && !a_then.empty()) {
			return false;
		}
		job.needs = a_engine.Values();
		job.then = std::move(a_then);
		a_engine.Queue(std::move(job));
		return taken;
	}

	// What the finished head shows of the shape the save has.
	enum class Seen
	{
		kNoneToExpect,
		kBack,
		kMissing,
		kNotMeasured,
	};

	enum class Next
	{
		kDone,
		kAgain,    // the edit goes on once more
		kLost,     // it did, and the shape is still not there
		kUnknown,  // it was put on, and the head could not say
	};

	// a_put: the preset with the shape was taken since the load. a_plain: there is
	// a head without it to measure against. a_again: it was put on again already.
	constexpr Next After(Seen a_seen, bool a_put, bool a_plain, bool a_again)
	{
		if (a_seen == Seen::kNoneToExpect || a_seen == Seen::kBack) {
			return Next::kDone;
		}
		const bool absent = a_seen == Seen::kMissing || !a_put;
		if (!a_again && (absent || !a_plain)) {
			return Next::kAgain;
		}
		return absent ? Next::kLost : Next::kUnknown;
	}
}

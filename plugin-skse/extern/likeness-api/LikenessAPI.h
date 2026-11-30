#pragma once

// Likeness plugin API, version 3 (version 1, plus GetHotkey appended in
// version 2, plus Parse, GenerateFromSpec, Next and the "sections" result field
// appended in version 3).
//
// Licence: MIT (see the LICENSE file next to this header). Copy this header
// wholesale into your project; it needs nothing from Likeness's source and
// nothing from CommonLibSSE or SKSE - only standard C++ types. The only
// SKSE call you make is Dispatch(), which you already have.
//
// What Likeness offers: it turns a text description into a RaceMenu preset
// (.jslot) written to Data\SKSE\Plugins\CharGen\Presets\, WITHOUT touching the
// player. Loading the preset onto an actor is the caller's job (for example
// with RaceMenu's own preset loading). Likeness never applies anything.
//
// Usage, after SKSE has sent kPostPostLoad to your plugin:
//
//     LikenessAPI::SKSEMessages::RequestPluginInterface req{};
//     req.version                = LikenessAPI::PluginAPIVersion::Latest;
//     req.pluginInterface        = &yourState.likeness;   // IPluginInterface*
//     req.readinessEventListener = &yourState.listener;   // must outlive the process
//     SKSE::GetMessagingInterface()->Dispatch(
//         LikenessAPI::SKSEMessages::RequestPluginInterface::type,
//         &req, sizeof(req), LikenessAPI::kPluginName);
//     if (yourState.likeness) { /* Likeness is installed */ }
//
// Likeness listens to messages sent by plugins named "Lifecast" and by itself,
// besides the "SKSE" sender every plugin hears. A consumer under another
// plugin name must be added to Likeness first (see the repository notes).
// Detect Likeness before sending: GetModuleHandleW(L"Likeness.dll") is null
// when it is not installed, and then there is nothing to ask.
//
// The interface is not safe to USE until your listener receives
// LikenessIsReady(). After LikenessIsNoLongerReady() stop using it.
//
// Threading: call every method on the game's main thread. Result callbacks
// are delivered on the main thread, always later than the call that made the
// request (never from inside it).
//
// ABI: methods are only ever APPENDED at the end of a class. Anything that
// changes the meaning of an existing method, or reorders or removes one,
// is a new PluginAPIVersion with its own interface class.

#include <cstdint>

namespace LikenessAPI
{
    inline constexpr const char* kPluginName = "Likeness";

    enum class PluginAPIVersion : std::uint32_t
    {
        Invalid = 0,
        v1      = 1,
        v2      = 2,  // v1 + GetHotkey() at the end of IPluginInterface
        v3      = 3,  // v2 + Parse(), GenerateFromSpec(), Next() at the end,
                      // and the "sections" field in the preset answer
        Latest  = v3
    };

    // Delivered once per request, on the main thread. a_json is a UTF-8 (in
    // practice ASCII) JSON object valid only during the call; copy it if you
    // need it later.
    //
    // THE PRESET ANSWER - to Generate, Refine, Random and, in version 3,
    // GenerateFromSpec and Next. Shape:
    //
    //   { "id": 3, "ok": true, "why": "",
    //     "summary": [ "Race: Nord (female), weight 40", "eyes: ...", ... ],
    //     "preset": "Likeness_Lifecast_3",
    //     "approx": [ "what ended up estimated or at its limit", ... ],
    //     "ms": 412,
    //     "sections": [ ... ] }                       (version 3, see below)
    //
    //   id      the id the request call returned
    //   ok      false = nothing was written; why says what stopped it
    //   why     short English reason when ok is false, empty otherwise.
    //           Stable codes: "not-ready", "cancelled", "empty-text",
    //           "unknown-id" (Refine or Next of an id Likeness does not
    //           remember); version 3 adds "invalid-spec" (GenerateFromSpec of
    //           text that is not a JSON object), "unknown-slot" (Next in a
    //           slot the earlier answer has no head part in) and "no-next"
    //           (Next in a slot that had fewer than two candidates);
    //           anything else is a human-readable message.
    //   summary readable lines of what Likeness understood (the same lines
    //           in version 3 as in version 2)
    //   preset  file name WITHOUT folder and WITHOUT extension, in
    //           Data\SKSE\Plugins\CharGen\Presets\. Likeness keeps a small
    //           ring of these names and overwrites the oldest. The file is
    //           deleted when RaceMenu closes, unless it was replaced after
    //           Likeness wrote it: Likeness keeps the size and modification
    //           time of each file it writes in a menu session and, on close,
    //           deletes only those that still match. A file the player saved
    //           over (any write that changes its size or time) stays and is
    //           the player's. Load it in the same menu session; do not keep
    //           the name for the next one.
    //   approx  what is estimated or at a limit (not an error)
    //   ms      time from the request to the answer
    //   sections (version 3) the result by section, in the order and with
    //           the titles of Likeness's own panel; [] when ok is false.
    //           Each section is
    //             { "key": "parts", "title": "Head parts", "tone": "normal",
    //               "lines": [ "eyes: MarkarthEyesBlue (keyword-match) match 1 of 3" ] }
    //           key    stable id: "identity", "parts", "unmatched",
    //                  "hairColor", "shape", "extended", "tints",
    //                  "specWarnings", "notes", "rnamWarnings", "unresolved",
    //                  "preset". "identity", "parts" and "preset" are always
    //                  there; the others only when they have lines.
    //           title  English heading to show
    //           tone   "normal", "warn", "bad", "dim" or "good" (how
    //                  Likeness's panel colours the lines)
    //           lines  readable lines
    //           The "parts" section also has
    //             "parts": [ { "slot": "eyes", "editorID": "MarkarthEyesBlue",
    //                          "source": "keyword-match", "chosen": 0,
    //                          "candidates": 3, "hasNext": true }, ... ]
    //           slot is what Next takes; chosen indexes the candidates (0 =
    //           best); hasNext is candidates >= 2.
    //
    // THE PARSE ANSWER - to Parse (version 3) only. Nothing is written.
    //
    //   { "id": 4, "ok": true, "why": "", "mode": "rules",
    //     "spec": "{\n  \"spec\": 1,\n  \"identity\": { ... } ... }",
    //     "notes": [ "what the parser did", ... ],
    //     "ms": 2 }
    //
    //   mode    the parser that ran: "rules" or "llm"
    //   spec    the spec JSON as TEXT, pretty-printed, exactly as the parser
    //           wrote it ("" when ok is false). Show or edit it, then pass it
    //           to GenerateFromSpec.
    //   notes   readable lines of what the parser did
    //   why     as above: "not-ready", "cancelled", "empty-text", or a message
    //
    // New fields may be appended to either object in later minor releases;
    // ignore keys you do not know.
    using ResultCallback = void (*)(std::uint32_t a_id, const char* a_json, void* a_user);

    // Implemented BY THE CALLER (Lifecast): the host that shows the Likeness
    // section inside its own interface. Register one with RegisterHost().
    class IHost
    {
    public:
        // Shows the Likeness section. Return false when the host cannot show
        // it right now (its editor is closed): Likeness then opens its own
        // standalone panel instead. Called on the main thread.
        virtual bool ShowSection() = 0;
    };

    // Implemented BY THE CALLER: told when Likeness becomes ready or stops
    // being ready. Must stay valid until the process ends.
    class IReadinessListener
    {
    public:
        virtual void LikenessIsReady()         = 0;
        virtual void LikenessIsNoLongerReady() = 0;
    };

    class IPluginInterface
    {
    public:
        // The version this object implements.
        virtual PluginAPIVersion GetPluginAPIVersion() = 0;

        // Likeness's own version, "major.minor.patch" (valid for the process).
        virtual const char* GetLikenessVersion() = 0;

        // True between LikenessIsReady() and LikenessIsNoLongerReady().
        virtual bool IsReady() = 0;

        // Registers the host that shows the Likeness section. Likeness keeps
        // the pointer until the process ends or until RegisterHost(nullptr).
        // While a host is registered and the user's "panel" setting is
        // "auto", Likeness's hotkey calls IHost::ShowSection() instead of
        // opening Likeness's own panel. Returns true when stored.
        virtual bool RegisterHost(IHost* a_host) = 0;

        // Text description -> preset. Returns the request id (never 0 when
        // a_callback is not null); the answer arrives through a_callback.
        // Returns 0 and does nothing when a_callback is null. Asked while
        // Likeness is not ready: the answer is ok=false, why="not-ready".
        virtual std::uint32_t Generate(const char* a_text,
            ResultCallback a_callback, void* a_user) = 0;

        // Adjusts the result of an earlier request with a short phrase
        // ("make the nose smaller"). a_previousId is the id of an earlier
        // answer with ok=true; Likeness remembers the last 16. Otherwise the
        // answer is ok=false, why="unknown-id".
        virtual std::uint32_t Refine(std::uint32_t a_previousId, const char* a_text,
            ResultCallback a_callback, void* a_user) = 0;

        // A random preset, built from what is installed.
        virtual std::uint32_t Random(ResultCallback a_callback, void* a_user) = 0;

        // Cancels a request that has not been answered. Returns true when it
        // was still pending; its answer then arrives with ok=false,
        // why="cancelled" and nothing is written. Returns false when the id
        // is unknown or already answered.
        virtual bool Cancel(std::uint32_t a_id) = 0;

        // Settings, described by a schema so the caller can draw them without
        // knowing the keys. Each returned string stays valid until the next
        // call of the SAME method.
        //
        // SettingsSchema(): JSON array of
        //   { "key", "type", "label", "options", "default", "restart" }
        // type is one of: bool, int, float, enum, text, secret. options is
        // the list of allowed values for enum, empty otherwise. restart is
        // true when a change only takes effect on the next game start.
        virtual const char* SettingsSchema() = 0;

        // SettingsGet(): JSON object, key -> current value (bool, number or
        // string). A secret key is only ever "set" or "unset".
        virtual const char* SettingsGet() = 0;

        // Sets one key. a_value is always text: "true"/"false" for bool,
        // digits for int and float, an option for enum, anything for text and
        // secret (an empty secret clears it). Returns false when the key is
        // unknown or the value is not valid; SettingsLastError() says why.
        // The value is saved in a Likeness file; it is never written to the
        // caller's files.
        virtual bool SettingsSet(const char* a_key, const char* a_value) = 0;

        // Reason of the last SettingsSet() that returned false.
        virtual const char* SettingsLastError() = 0;

        // ---- Appended in version 2. Call it only when the interface you got
        // ---- answers GetPluginAPIVersion() >= v2 (Likeness accepts a request
        // ---- for v1 or later; a caller built on the v1 header never sees it).

        // The key that opens Likeness, as Likeness.jsonc stores it: a
        // DirectInput scancode (the Numpad 2 default is 80) and a modifier
        // bit mask. Likeness.jsonc keeps ONE key and no modifiers, so
        // *a_modifiers is 0 in this version (no bit is assigned yet; do not
        // read meaning into the others). Either pointer may be null. Returns
        // true when *a_scancode was written, false when a_scancode is null
        // or the hotkey is not known (config not read yet). Reflects the
        // value Likeness is using now: a SettingsSet() of "overlayHotkey" is
        // saved at once but only takes effect on the next game start, and
        // this keeps returning the key in use until then.
        virtual bool GetHotkey(std::uint32_t* a_scancode, std::uint32_t* a_modifiers) = 0;

        // ---- Appended in version 3. Call them only when the interface you
        // ---- got answers GetPluginAPIVersion() >= v3 (Likeness accepts a
        // ---- request for v1, v2 or v3; a caller built on an older header
        // ---- never sees them). Each answers through a_callback, like
        // ---- Generate: the id is never 0 when a_callback is not null, 0 and
        // ---- nothing done when it is null; Cancel works on them.

        // Text description -> spec, nothing written: Likeness's own "Parse
        // Description". The answer is THE PARSE ANSWER (above), not a preset.
        // Blank text: ok=false, why="empty-text".
        virtual std::uint32_t Parse(const char* a_text,
            ResultCallback a_callback, void* a_user) = 0;

        // Spec JSON text -> preset: Likeness's own "Generate" on a spec the
        // caller holds (for example the one Parse gave, edited). The answer
        // is THE PRESET ANSWER. Text that is not a JSON object: ok=false,
        // why="invalid-spec"; blank text: why="empty-text". A JSON object the
        // resolver cannot use fails with a readable why, nothing written.
        virtual std::uint32_t GenerateFromSpec(const char* a_specJson,
            ResultCallback a_callback, void* a_user) = 0;

        // The next candidate for one head part: Likeness's own "Next" button.
        // a_resultId is an earlier answer with ok=true (any of the preset
        // requests; the same last 16 Refine remembers), a_slot the "slot" of
        // one of its head parts (sections, key "parts"). Likeness writes the
        // earlier spec again with that slot moved to its next candidate,
        // after the last back to the first. The answer is THE PRESET ANSWER
        // with a new id and a new preset name. ok=false: why="unknown-id",
        // "unknown-slot" or "no-next" (that slot had fewer than two
        // candidates), nothing written.
        virtual std::uint32_t Next(std::uint32_t a_resultId, const char* a_slot,
            ResultCallback a_callback, void* a_user) = 0;
    };

    namespace SKSEMessages
    {
        // Sent to Likeness through SKSE's messaging interface (receiver
        // kPluginName). Likeness writes the interface pointer through
        // pluginInterface; it stays null when Likeness cannot satisfy the
        // request (version not supported, no listener, message too short).
        // Do not send this from inside a readiness callback.
        struct RequestPluginInterface
        {
            static constexpr std::uint32_t type = 0x4C4B4E31;  // "LKN1"

            PluginAPIVersion    version;
            IPluginInterface**  pluginInterface;
            IReadinessListener* readinessEventListener;
        };
    }
}

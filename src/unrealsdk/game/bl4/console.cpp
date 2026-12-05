#include "unrealsdk/pch.h"

#include "unrealsdk/commands.h"
#include "unrealsdk/config.h"
#include "unrealsdk/game/bl4/bl4.h"
#include "unrealsdk/hook_manager.h"
#include "unrealsdk/memory.h"
#include "unrealsdk/unreal/classes/ufunction.h"
#include "unrealsdk/unreal/classes/uobject.h"
#include "unrealsdk/unreal/classes/uobject_funcs.h"
#include "unrealsdk/unreal/properties/copyable_property.h"
#include "unrealsdk/unreal/properties/zarrayproperty.h"
#include "unrealsdk/unreal/properties/zobjectproperty.h"
#include "unrealsdk/unreal/properties/zstrproperty.h"
#include "unrealsdk/unreal/properties/zstructproperty.h"
#include "unrealsdk/unreal/structs/fname.h"
#include "unrealsdk/unreal/structs/fstring.h"
#include "unrealsdk/unreal/wrappers/gobjects.h"
#include "unrealsdk/unreal/wrappers/unreal_pointer.h"
#include "unrealsdk/unreal/wrappers/unreal_pointer_funcs.h"
#include "unrealsdk/unreal/wrappers/wrapped_array.h"
#include "unrealsdk/unreal/wrappers/wrapped_struct.h"
#include "unrealsdk/unrealsdk.h"

#if UNREALSDK_FLAVOUR == UNREALSDK_FLAVOUR_OAK2 && !defined(UNREALSDK_IMPORTING)

using namespace unrealsdk::unreal;

namespace unrealsdk::game {

namespace {

const std::wstring INJECT_CONSOLE_FUNC = L"/Script/Engine.PlayerController:ClientSetHUD";
const constexpr auto INJECT_CONSOLE_TYPE = hook_manager::Type::PRE;
const std::wstring INJECT_CONSOLE_ID = L"unrealsdk_bl4_inject_console";

const constexpr auto MAX_HISTORY_ENTRIES = 50;

UObject* console = nullptr;

void static_uconsole_output_text(const std::wstring& str) {
    static const auto idx = config::get_int("unrealsdk.uconsole_output_text_vf_index")
                                .value_or(88);  // NOLINT(readability-magic-numbers)

    if (console == nullptr) {
        return;
    }

    // UConsole::OutputText does not print anything on a completely empty line - we would prefer to
    // call UConsole::OutputTextLine, but that got completely inlined
    // If we have an empty string, replace with with a single newline.
    static const std::wstring newline = L"\n";
    TemporaryFString fstr{str.empty() ? newline : str};
    console->call_virtual_function<void, TemporaryFString*>(idx, &fstr);
}

using console_command_func = void(UObject* console_obj, UnmanagedFString* raw_line);

// In most hooks we leave the original function pointer uninitialized, explicitly init to null so we
// can use it in the console ready check
console_command_func* console_command_ptr = nullptr;

void console_command_hook(UObject* console_obj, UnmanagedFString* raw_line) {
    try {
        std::wstring line = *raw_line;

        // Since this is a hook on UConsole, and since the game doesn't seem to be running it's own
        // commands through it, just always consider it direct user input
        // I don't really know what interface automated commands would come through, if any
        if (commands::impl::is_command_valid(line, true)) {
            // Update the history buffer
            {
                // History buffer is oldest at index 0, newest at count
                // UE behavior is to remove the current line if it exists, then add it at the
                // bottom, and finally trim any overflowing entries from the top

                // Since we know we can never overflow if the current line already exists in the
                // buffer, we can combine the two memmoves

                auto history_buffer = console_obj->get<ZArrayProperty>(L"HistoryBuffer"_fn);
                auto history_size = history_buffer.size();

                size_t matching_idx = history_size;
                for (size_t i = 0; i < history_size; i++) {
                    if (history_buffer.get_at<ZStrProperty>(i) == line) {
                        matching_idx = i;
                    }
                }

                bool needs_move{};
                size_t dropped_idx{};

                // If no match
                if (matching_idx == history_size) {
                    // If we're exactly at max size, we'll need to move too, since we're about to
                    // add one
                    needs_move = history_size >= MAX_HISTORY_ENTRIES;
                    dropped_idx = 0;
                } else {
                    needs_move = true;
                    dropped_idx = matching_idx;
                }

                if (needs_move) {
                    history_buffer.destroy_at<ZStrProperty>(dropped_idx);

                    // If the entry to drop is right at the end of the array, don't bother moving
                    // anything, just lower the count
                    if (dropped_idx != (history_size - 1)) {
                        const auto data = reinterpret_cast<uintptr_t>(history_buffer.base->data);
                        const auto element_size = history_buffer.type->ElementSize();

                        const auto dest = data + (dropped_idx * element_size);
                        const auto remaining_size = (history_size - dropped_idx) * element_size;
                        memmove(reinterpret_cast<void*>(dest),
                                reinterpret_cast<void*>(dest + element_size), remaining_size);
                    }

                    history_size--;
                }

                history_buffer.resize(history_size + 1);
                history_buffer.set_at<ZStrProperty>(history_size, line);

                // UE would normally call UObject::SaveConfig here, but it's a pain to get to for
                // just this, and we'll see if people actually complain
            }

            /*
            This is a little awkward.
            Since we can't let execution though to the unreal function, we're responsible for
            printing the executed command line.

            We do this via output text directly, rather than the LOG macro, so that it's not
            affected by the console log level, and so that it happens immediately (the LOG macro is
            queued, and can get out of order with respect to native engine messages).

            However, for custom console commands it's also nice to see what the command was in the
            log file, since you'll see all their output too.

            We don't really expose a "write to log file only", since it's not usually something
            useful, so as a compromise just use the LOG macro on the lowest possible log level, and
            assume the lowest people practically set their console log level to is dev warning.
            */
            auto msg = std::format(L">>> {} <<<", line);
            static_uconsole_output_text(msg);
            LOG(MIN, L"{}", msg);

            try {
                commands::impl::run_command(line);
            } catch (const std::exception& ex) {
                LOG(ERROR, "An exception occurred while running a console command: {}", ex.what());
            }

            return;
        }

    } catch (const std::exception& ex) {
        LOG(ERROR, "An exception occurred during the ConsoleCommand hook: {}", ex.what());
    }

    console_command_ptr(console_obj, raw_line);
}

bool inject_console_hook(const hook_manager::Details& hook) {
    hook_manager::remove_hook(INJECT_CONSOLE_FUNC, INJECT_CONSOLE_TYPE, INJECT_CONSOLE_ID);
    LOG(INFO, "Injecting console");

    auto local_player = hook.obj->get<ZObjectProperty>(L"Player"_fn);
    auto viewport = local_player->get<ZObjectProperty>(L"ViewportClient"_fn);
    auto console_property =
        viewport->Class()->find_prop_and_validate<ZObjectProperty>(L"ViewportConsole"_fn);
    console = viewport->get(console_property);

    if (console == nullptr) {
        auto default_console = console_property->PropertyClass()->ClassDefaultObject();
        console = unrealsdk::construct_object(default_console->Class(), viewport);
        viewport->set<ZObjectProperty>(L"ViewportConsole"_fn, console);
    }

    console->set<ZObjectProperty>(L"ConsoleTargetPlayer"_fn, local_player);

    static const auto console_command_vf_idx =
        config::get_int("unrealsdk.uconsole_console_command_vf_index")
            .value_or(86);  // NOLINT(readability-magic-numbers)

    // This function is known to be slow to unpack
    bl4::detour_once_executable(console->vftable[console_command_vf_idx], console_command_hook,
                                &console_command_ptr, "ConsoleCommand");

    LOG(MISC, "Injected console");

    // TODO: may be able to replace this loop with find class -> default object

    // There isn't really a good path to the input settings class, which should be a singleton, so
    // just search through gobjects for the default object ¯\_(ツ)_/¯
    const auto input_settings_fn = L"InputSettings"_fn;
    for (const auto& inner_obj : gobjects()) {
        if (inner_obj->Class()->Name() != input_settings_fn) {
            continue;
        }

        auto wanted_console_key = config::get_str("unrealsdk.console_key");

        auto arr = inner_obj->get<ZArrayProperty>(L"ConsoleKeys"_fn);
        if (arr.size() > 0) {
            auto existing_fname = arr.get_at<ZStructProperty>(0).get<ZNameProperty>(L"KeyName"_fn);

            // It seems we do have tilde as a default console key in this game. Rather than just
            // accept that like we do in other games (where there's no default), if the user's
            // specified a key, overwrite it.
            if (wanted_console_key.has_value()) {
                FName wanted_fname{std::string{*wanted_console_key}};
                if (existing_fname == wanted_fname) {
                    // Or not in this case :)
                    LOG(MISC, "Console key is already set to {}", existing_fname);
                } else {
                    // Technically we might be throwing away other keys in later slots, but you did
                    // say you wanted this one
                    arr.resize(1);
                    arr.get_at<ZStructProperty>(0).set<ZNameProperty>(L"KeyName"_fn, wanted_fname);

                    LOG(MISC, "Set console key to '{}'", wanted_fname);
                }
            } else {
                LOG(MISC, "Console key is already set to {}", existing_fname);
            }

        } else {
            FName wanted_fname{std::string{wanted_console_key.value_or("Tilde")}};
            arr.resize(1);
            arr.get_at<ZStructProperty>(0).set<ZNameProperty>(L"KeyName"_fn, wanted_fname);

            LOG(MISC, "Set console key to '{}'", wanted_fname);
        }
    }

    return false;
}

}  // namespace

void BL4Hook::inject_console(void) {
    LOG(INFO, "Adding console hook");
    hook_manager::add_hook(INJECT_CONSOLE_FUNC, INJECT_CONSOLE_TYPE, INJECT_CONSOLE_ID,
                           &inject_console_hook);
}

void BL4Hook::uconsole_output_text(const std::wstring& str) const {
    static_uconsole_output_text(str);
}

bool BL4Hook::is_console_ready(void) const {
    return console != nullptr && console_command_ptr != nullptr;
}

}  // namespace unrealsdk::game

#endif

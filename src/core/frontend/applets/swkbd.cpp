// Copyright 2018 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#include <algorithm>
#include <cctype>
#ifdef __EMSCRIPTEN__
#include <cstdlib>
#include <emscripten/em_js.h>
#endif
#include "common/assert.h"
#include "common/logging/log.h"
#include "common/string_util.h"
#include "core/core.h"
#include "core/frontend/applets/swkbd.h"
#include "core/hle/service/cfg/cfg.h"

#ifdef __EMSCRIPTEN__
// The prompt is a JS promise, so it is started here and polled: blocking on it would need Asyncify.
EM_JS_DEPS(keyboard_prompt, "$UTF8ToString,$stringToNewUTF8");

EM_JS(void, StartKeyboardPrompt, (const char* hint_ptr, int max_length), {
    const hint = UTF8ToString(hint_ptr);
    const request = {done : false, text : null};
    Module.keyboardRequest = request;
    const ask = Module.getInputText
                    ? Module.getInputText({hint : hint, maxLength : max_length, password : false})
                    : window.prompt(hint, "") || null;
    Promise.resolve(ask)
        .then(function(text) { request.text = typeof text === "string" ? text : null; })
        .catch(function(error) { console.error("getInputText failed:", error); })
        .finally(function() { request.done = true; });
});

// Returns 0 while the prompt is open, -1 when it was cancelled, else a malloc'd string.
EM_JS(char*, TakeKeyboardPrompt, (), {
    const request = Module.keyboardRequest;
    if (!request || !request.done)
        return 0;
    Module.keyboardRequest = null;
    return request.text === null ? -1 : stringToNewUTF8(request.text);
});
#endif

namespace Frontend {

ValidationError SoftwareKeyboard::ValidateFilters(const std::string& input) const {
    if (config.filters.prevent_digit) {
        if (std::count_if(input.begin(), input.end(),
                          [](unsigned char c) { return std::isdigit(c); }) > config.max_digits) {
            return ValidationError::MaxDigitsExceeded;
        }
    }
    if (config.filters.prevent_at) {
        if (input.find('@') != std::string::npos) {
            return ValidationError::AtSignNotAllowed;
        }
    }
    if (config.filters.prevent_percent) {
        if (input.find('%') != std::string::npos) {
            return ValidationError::PercentNotAllowed;
        }
    }
    if (config.filters.prevent_backslash) {
        if (input.find('\\') != std::string::npos) {
            return ValidationError::BackslashNotAllowed;
        }
    }
    if (config.filters.prevent_profanity) {
        // TODO: check the profanity filter
        LOG_INFO(Frontend, "App requested swkbd profanity filter, but its not implemented.");
    }
    return ValidationError::None;
}

ValidationError SoftwareKeyboard::ValidateInput(const std::string& input) const {
    ValidationError error;
    if ((error = ValidateFilters(input)) != ValidationError::None) {
        return error;
    }

    // 3DS uses UTF-16 string to test string size
    std::u16string u16input = Common::UTF8ToUTF16(input);

    if (u16input.size() > config.max_text_length) {
        return ValidationError::MaxLengthExceeded;
    }

    bool is_blank =
        std::all_of(input.begin(), input.end(), [](unsigned char c) { return std::isspace(c); });
    bool is_empty = input.empty();
    switch (config.accept_mode) {
    case AcceptedInput::FixedLength:
        if (u16input.size() != config.max_text_length) {
            return ValidationError::FixedLengthRequired;
        }
        break;
    case AcceptedInput::NotEmptyAndNotBlank:
        if (is_blank) {
            return ValidationError::BlankInputNotAllowed;
        }
        if (is_empty) {
            return ValidationError::EmptyInputNotAllowed;
        }
        break;
    case AcceptedInput::NotBlank:
        if (is_blank) {
            return ValidationError::BlankInputNotAllowed;
        }
        break;
    case AcceptedInput::NotEmpty:
        if (is_empty) {
            return ValidationError::EmptyInputNotAllowed;
        }
        break;
    case AcceptedInput::Anything:
        return ValidationError::None;
    default:
        // TODO(jroweboy): What does hardware do in this case?
        LOG_CRITICAL(Frontend, "Application requested unknown validation method. Method: {}",
                     config.accept_mode);
        UNREACHABLE();
    }

    return ValidationError::None;
}

ValidationError SoftwareKeyboard::ValidateButton(u8 button) const {
    switch (config.button_config) {
    case ButtonConfig::None:
        return ValidationError::None;
    case ButtonConfig::Single:
        if (button != 0) {
            return ValidationError::ButtonOutOfRange;
        }
        break;
    case ButtonConfig::Dual:
        if (button > 1) {
            return ValidationError::ButtonOutOfRange;
        }
        break;
    case ButtonConfig::Triple:
        if (button > 2) {
            return ValidationError::ButtonOutOfRange;
        }
        break;
    default:
        UNREACHABLE();
    }
    return ValidationError::None;
}

ValidationError SoftwareKeyboard::Finalize(const std::string& text, u8 button) {
    // Skip check when OK is not pressed
    if (button == static_cast<u8>(config.button_config)) {
        ValidationError error;
        if ((error = ValidateInput(text)) != ValidationError::None) {
            return error;
        }
        if ((error = ValidateButton(button)) != ValidationError::None) {
            return error;
        }
    }
    data = {text, button};
    data_ready = true;
    return ValidationError::None;
}

bool SoftwareKeyboard::DataReady() {
    return data_ready;
}

const KeyboardData& SoftwareKeyboard::ReceiveData() {
    data_ready = false;
    return data;
}

DefaultKeyboard::DefaultKeyboard(Core::System& system_) : system(system_) {}

void DefaultKeyboard::Execute(const Frontend::KeyboardConfig& config_) {
    SoftwareKeyboard::Execute(config_);

#ifdef __EMSCRIPTEN__
    const char* hint =
        this->config.hint_text.empty() ? "Enter text:" : this->config.hint_text.c_str();
    StartKeyboardPrompt(hint, static_cast<int>(this->config.max_text_length));
#else
    auto cfg = Service::CFG::GetModule(system);
    std::string username = Common::UTF16ToUTF8(cfg->GetUsername());
    switch (this->config.button_config) {
    case ButtonConfig::None:
    case ButtonConfig::Single:
        Finalize(username, 0);
        break;
    case ButtonConfig::Dual:
        Finalize(username, 1);
        break;
    case ButtonConfig::Triple:
        Finalize(username, 2);
        break;
    default:
        UNREACHABLE();
    }
#endif
}

#ifdef __EMSCRIPTEN__
bool DefaultKeyboard::DataReady() {
    char* js_result = TakeKeyboardPrompt();
    if (!js_result) {
        return SoftwareKeyboard::DataReady();
    }

    const bool cancelled = js_result == reinterpret_cast<char*>(-1);
    std::string text = cancelled ? std::string{} : std::string{js_result};
    if (!cancelled) {
        std::free(js_result);
    }

    u8 ok_button;
    u8 cancel_button = 0;
    switch (this->config.button_config) {
    case ButtonConfig::None:
    case ButtonConfig::Single:
        ok_button = 0;
        break;
    case ButtonConfig::Dual:
        ok_button = 1;
        break;
    case ButtonConfig::Triple:
        ok_button = 2;
        break;
    default:
        UNREACHABLE();
    }
    Finalize(text, cancelled ? cancel_button : ok_button);
    return SoftwareKeyboard::DataReady();
}
#endif

void DefaultKeyboard::ShowError(const std::string& error) {
    LOG_ERROR(Applet_SWKBD, "Default keyboard text is unaccepted! error: {}", error);
}

} // namespace Frontend

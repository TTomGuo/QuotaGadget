#include "GadgetWindow.h"

namespace qg {

void GadgetWindow::activate(const Hit& button) {
    auto& config = model.config;
    auto& view = model.view;
    clearTip();
    const auto previousFace = view.face;
    const bool previousCompact = config.compact;
    switch (button.action) {
    case Action::UseReset: {
        const auto* row = model.selectedResetRow();
        if (row && canUseSavedReset(*row) && !model.view.resetting && !jobs.mergeRefresh(row->account, false))
            menu.replace(buildResetConfirmation(*row));
        else menu.hide();
        return;
    }
    case Action::ConfirmReset: {
        const auto* row = model.selectedResetRow();
        if (auto task = model.prepareReset(row && jobs.mergeRefresh(row->account, false))) {
            try {
                jobs.start(hwnd, std::move(*task));
                SetTimer(hwnd, spinTimer, 33, nullptr);
            } catch (...) {
                model.view.resetting.reset();
                throw;
            }
        }
        return;
    }
    case Action::Refresh:
        refresh(true);
        return;
    case Action::ToggleCompact:
        if (!IsWindowVisible(hwnd)) visibility(true);
        if (model.toggleSetting(config.compact)) {
            if (view.face == Face::Settings) settings.stopReorder();
            view.setFace(Face::Gadget);
        }
        break;
    case Action::Settings:
        if (!IsWindowVisible(hwnd)) visibility(true);
        view.setFace(Face::Settings);
        break;
    case Action::Done:
        settings.stopReorder();
        view.setFace(Face::Gadget);
        break;
    case Action::Hide:
        visibility(false);
        return;
    case Action::Show:
        visibility(true);
        return;
    case Action::Quit:
        close();
        return;
    default:
        if (!settings.apply(button)) return;
    }
    arrange(view.face != previousFace || config.compact != previousCompact);
    updateTray();
}

bool SettingsController::apply(const Hit& button) {
    auto& model = window.model;
    auto& config = model.config;
    auto& view = model.view;
    const auto hwnd = window.hwnd;
    switch (button.action) {
    case Action::Remove:
        stopReorder();
        model.removeAccountRow(button.index);
        break;
    case Action::AddCodex:
        add(ProviderKind::Codex);
        return false;
    case Action::AddClaude:
        add(ProviderKind::Claude);
        return false;
    case Action::AddAntigravity:
        add(ProviderKind::Antigravity);
        return false;
    case Action::Cancel:
        window.jobs.cancelSignIn();
        view.status = L"Cancelling sign-in…";
        break;
    case Action::AlwaysOnTop:
        model.toggleSetting(config.alwaysOnTop);
        SetWindowPos(hwnd, config.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        break;
    case Action::ToggleStartup:
        model.toggleStartup(setLaunchAtStartup, L"Could not change Windows startup.");
        break;
    case Action::ThemeAuto:
    case Action::ThemeDark:
    case Action::ThemeLight:
        model.setTheme(button.action, false);
        window.theme();
        break;
    case Action::AutoUpdateApp:
        if (model.toggleSetting(config.autoUpdateApp)) window.scheduleAppUpdate();
        break;
    case Action::UpdateApp:
        window.checkAppUpdate(true);
        return false;
    default:
        return false;
    }
    return true;
}

void SettingsController::add(ProviderKind provider) {
    if (auto task = window.model.prepareAddAccount(provider)) {
        try {
            window.jobs.start(window.hwnd, std::move(*task));
            SetTimer(window.hwnd, GadgetWindow::spinTimer, 33, nullptr);
        } catch (...) {
            window.model.view.signingIn = false;
            throw;
        }
    }
    window.arrange();
}

void SettingsController::stopReorder() {
    if (window.animating) KillTimer(window.hwnd, GadgetWindow::reorderTimer);
    window.animating = false;
    window.model.view.reorder.clear();
    window.releasePointer();
}
void SettingsController::animationFrame(uint64_t now) {
    bool active = window.model.view.reorder.advance(now);
    if (active && !window.animating)
        window.animating = SetTimer(window.hwnd, GadgetWindow::reorderTimer, 16, nullptr) != 0;
    if (!active && window.animating) {
        KillTimer(window.hwnd, GadgetWindow::reorderTimer);
        window.animating = false;
    }
    if (active && !window.animating) window.model.view.reorder.clear();
    window.layout = makeLayout(window.model.config, window.model.view);
    InvalidateRect(window.hwnd, nullptr, FALSE);
}
void SettingsController::cancelDrag() {
    auto now = steadyMillis();
    window.model.view.reorder.finish(false, now);
    window.releasePointer();
    animationFrame(now);
}
void SettingsController::moveRow(float clientY) {
    if (window.layout.cards.empty()) return;
    auto now = steadyMillis();
    window.model.view.reorder.move(clientY - window.layout.cards.front().y, window.grabOffset, now);
    animationFrame(now);
}
} // namespace qg

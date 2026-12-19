#pragma once

namespace Fixes::StuckMouseButtons
{
    namespace detail
    {
        class MenuOpenCloseEventSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            static MenuOpenCloseEventSink* GetSingleton()
            {
                static MenuOpenCloseEventSink singleton;
                return &singleton;
            }

        private:
            MenuOpenCloseEventSink() = default;
            MenuOpenCloseEventSink(const MenuOpenCloseEventSink&) = delete;
            MenuOpenCloseEventSink& operator=(const MenuOpenCloseEventSink&) = delete;

            // Dovakarn: one MouseUp per held button (the state is a mask: bit 0 left, 1 right, 2 middle), not only the left
            static void TrySendMouseUp(RE::IMenu* a_menu, std::uint32_t a_buttons)
            {
                auto* cursor = RE::MenuCursor::GetSingleton();
                if (!cursor)
                    return;

                for (std::uint32_t button = 0; button < 32; ++button) {
                    if ((a_buttons & (1u << button)) == 0)
                        continue;
                    RE::GFxMouseEvent mouseUp(
                        RE::GFxEvent::EventType::kMouseUp,
                        button,
                        cursor->cursorPosX,
                        cursor->cursorPosY,
                        0.0f,
                        0);

                    a_menu->uiMovie->HandleEvent(mouseUp);
                }
            }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::MenuOpenCloseEvent* a_event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                if (!a_event || !a_event->opening || a_event->menuName == RE::CursorMenu::MENU_NAME)
                    return RE::BSEventNotifyControl::kContinue;

                SKSE::GetTaskInterface()->AddTask([menuName = std::string(a_event->menuName.c_str())]() {
                    auto* ui = RE::UI::GetSingleton();
                    if (!ui)
                        return;

                    RE::IMenu* openedMenu = nullptr;
                    auto       it = ui->menuMap.find(menuName.c_str());
                    if (it != ui->menuMap.end())
                        openedMenu = it->second.menu.get();

                    // Dovakarn: only a menu that takes the mouse can steal its button-up. A HUD-type menu, a fader or a
                    // notice opening while the player drags (an item model, the map) must not cut the drag off.
                    if (!openedMenu || !(openedMenu->UsesCursor() || openedMenu->PausesGame()))
                        return;

                    for (auto& menuPtr : ui->menuStack) {
                        auto* menu = menuPtr.get();
                        if (!menu || !menu->uiMovie || !menu->UsesCursor() || menu == openedMenu)
                            continue;

                        float         fx = 0.0f, fy = 0.0f;
                        std::uint32_t fButtons = 0;
                        menu->uiMovie->GetMouseState(0, &fx, &fy, &fButtons);

                        if (fButtons == 0)
                            continue;

                        TrySendMouseUp(menu, fButtons);
                    }
                });

                return RE::BSEventNotifyControl::kContinue;
            }
        };
    }

    inline void Install()
    {
        RE::UI::GetSingleton()->AddEventSink(detail::MenuOpenCloseEventSink::GetSingleton());
        logger::info("installed stuck mouse buttons fix"sv);
    }
}
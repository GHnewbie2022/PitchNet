#include "MenuHandler.h"

MenuHandler::MenuHandler() = default;

juce::StringArray MenuHandler::getMenuBarNames() {
#if JUCE_MAC
    if (pluginMode)
        return {TR("menu.edit")};
    return {TR("menu.file"), TR("menu.edit"), TR("menu.view")};
#else
    if (pluginMode)
        return {TR("menu.edit"), TR("menu.settings")};
    return {TR("menu.file"), TR("menu.edit"), TR("menu.view")};
#endif
}

juce::PopupMenu MenuHandler::getMenuForIndex(int menuIndex, const juce::String& /*menuName*/) {
    juce::PopupMenu menu;

    if (pluginMode) {
        if (menuIndex == 0) {
            // Edit menu
            if (commandManager) {
                menu.addCommandItem(commandManager, CommandIDs::undo);
                menu.addCommandItem(commandManager, CommandIDs::redo);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::selectAll);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::fourierFilter);
            }
        }
#if !JUCE_MAC
        else if (menuIndex == 1) {
            // Settings menu
            if (commandManager) {
                menu.addCommandItem(commandManager, CommandIDs::showSettings);
            }
        }
#endif
    } else {
        if (menuIndex == 0) {
            // File menu
            if (commandManager) {
                menu.addCommandItem(commandManager, CommandIDs::openFile);
                juce::PopupMenu recentMenu;
                if (recentFiles.isEmpty()) {
                    recentMenu.addItem(1, TR("menu.no_recent_files"), false, false);
                } else {
                    const int count = juce::jmin(kMaxRecentMenuItems, recentFiles.size());
                    for (int i = 0; i < count; ++i) {
                        juce::File file(recentFiles[i]);
                        const juce::String label =
                            juce::String(i + 1) + "  " + file.getFullPathName();
                        recentMenu.addItem(kRecentFileMenuBaseId + i, label);
                    }
                }
                menu.addSubMenu(TR("menu.recent_files"), recentMenu);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::saveProject);
                menu.addCommandItem(commandManager, CommandIDs::saveProjectAs);
                menu.addCommandItem(commandManager, CommandIDs::relinkRecording);
                menu.addCommandItem(commandManager, CommandIDs::projectLength);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::showWizard);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::exportAudio);
                menu.addCommandItem(commandManager, CommandIDs::exportMidi);
#if !JUCE_MAC
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::showSettings);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::showAbout);
#endif
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::quit);
            }
        } else if (menuIndex == 1) {
            // Edit menu
            if (commandManager) {
                menu.addCommandItem(commandManager, CommandIDs::undo);
                menu.addCommandItem(commandManager, CommandIDs::redo);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::selectAll);
                menu.addCommandItem(commandManager, CommandIDs::locatorsToClip);
                menu.addCommandItem(commandManager, CommandIDs::toggleSnap);
                menu.addCommandItem(commandManager, CommandIDs::soloEditedTrack);
                menu.addCommandItem(commandManager, CommandIDs::muteEditedTrack);
                menu.addCommandItem(commandManager, CommandIDs::toggleMetronome);
                menu.addCommandItem(commandManager, CommandIDs::barAtPlayhead);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::fourierFilter);
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::showPolyphonicLab);
            }
        } else if (menuIndex == 2) {
            // View menu: how notes are coloured (the user, 2026-11-28).
            const int now = noteColouring ? noteColouring() : 0;
            menu.addSectionHeader(TR("menu.note_colour"));
            const char* keys[] = {"menu.note_colour_accuracy", "menu.note_colour_track", "menu.note_colour_key"};
            for (int mode = 0; mode < 3; ++mode)
                menu.addItem(kNoteColouringBaseId + mode, TR(keys[mode]), true, mode == now);
            // For tests: the frame monitor and its test (2026-12-03).
            if (commandManager) {
                menu.addSeparator();
                menu.addCommandItem(commandManager, CommandIDs::frameMonitor);
                menu.addCommandItem(commandManager, CommandIDs::frameRateTest);
            }
        }
    }

    return menu;
}

#if JUCE_MAC
juce::PopupMenu MenuHandler::getMacExtraAppleMenu() const {
    juce::PopupMenu menu;

    if (commandManager) {
        menu.addCommandItem(commandManager, CommandIDs::showAbout);
        menu.addSeparator();
        menu.addCommandItem(commandManager, CommandIDs::showSettings);
    }

    return menu;
}
#endif

void MenuHandler::menuItemSelected(int menuItemID, int /*topLevelMenuIndex*/) {
    if (menuItemID >= kNoteColouringBaseId && menuItemID < kNoteColouringBaseId + 3) {
        if (onNoteColouringChosen)
            onNoteColouringChosen(menuItemID - kNoteColouringBaseId);
        return;
    }
    // Command items are handled automatically by ApplicationCommandManager
    if (menuItemID >= kRecentFileMenuBaseId &&
        menuItemID < kRecentFileMenuBaseId + kMaxRecentMenuItems) {
        const int idx = menuItemID - kRecentFileMenuBaseId;
        if (idx >= 0 && idx < recentFiles.size() && onRecentFileSelected) {
            onRecentFileSelected(juce::File(recentFiles[idx]));
        }
        return;
    }
}

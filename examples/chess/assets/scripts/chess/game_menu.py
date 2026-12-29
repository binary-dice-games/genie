"""The menu of the game scene: resume, settings, resign, back to the main menu."""
import genie
from genie import Behaviour
import scripts.chess.table as table


class GameMenu(Behaviour):
    def on_start(self):
        self.subscribe('clicked_MenuButton', lambda e: self.open('GameMenu'))
        self.subscribe('clicked_Resume', lambda e: genie.ui.close(self.object))
        self.subscribe('clicked_OpenSettings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Resign', self.on_resign)
        self.subscribe('clicked_ResignNo', lambda e: genie.ui.back())
        self.subscribe('clicked_ResignYes', self.on_resign_confirmed)
        self.subscribe('clicked_MainMenu', self.on_main_menu)
        self.subscribe('clicked_ResultMenu', self.on_main_menu)

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def on_resign(self, event):
        if table.game and not table.result and not table.waiting:
            self.open('ConfirmResign')

    def on_resign_confirmed(self, event):
        genie.ui.close(self.object)     # and the question above it
        table.resign()

    def on_main_menu(self, event):
        if genie.multiplayer.active:
            genie.multiplayer.disconnect()
        genie.scene.load('scenes/menu.scene')

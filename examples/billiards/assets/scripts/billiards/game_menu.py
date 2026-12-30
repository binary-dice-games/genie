"""The menu of the game scene: resume, settings, concede, back to the main menu. The
panel itself makes the game stand still (Pause Game of its UiPanelComponent)."""
import genie
from genie import Behaviour
import scripts.billiards.table as table


class GameMenu(Behaviour):
    def on_start(self):
        self.subscribe('clicked_MenuButton', lambda e: self.open_menu())
        self.subscribe('clicked_Resume', lambda e: genie.ui.close(self.object))
        self.subscribe('clicked_OpenSettings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Concede', lambda e: self.open('ConfirmConcede'))
        self.subscribe('clicked_ConcedeNo', lambda e: genie.ui.back())
        self.subscribe('clicked_ConcedeYes', lambda e: genie.ui.close(self.object))     # and the question above it
        self.subscribe('clicked_MainMenu', self.on_main_menu)
        self.subscribe('clicked_ResultMenu', self.on_main_menu)

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def open_menu(self):
        # Only the player who shoots can concede, and not while the balls roll.
        genie.scene.find('Concede').get_component('UiButtonComponent').interactable = \
            table.state in ('placing', 'aiming')
        self.open('GameMenu')

    def on_main_menu(self, event):
        genie.scene.load('scenes/menu.scene')

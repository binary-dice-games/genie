"""The pause: for who presses Pause, and when somebody's gamepad is gone."""
import genie
from genie import Behaviour
import scripts.arcade.run as run


class GameMenu(Behaviour):
    def on_create(self):
        self.over = False
        self.subscribe('pause', self.on_pause)
        self.subscribe('gamepad_disconnected', self.on_gone)
        self.subscribe('level_result', self.on_result)
        self.subscribe('clicked_Resume', lambda e: genie.ui.back())
        self.subscribe('clicked_Settings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Back', lambda e: genie.ui.back())
        self.subscribe('clicked_GiveUp', self.on_give_up)
        self.subscribe('clicked_MainMenu', lambda e: genie.scene.load(run.MENU))

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def on_result(self, event):
        self.over = True

    def on_pause(self, event):
        if event['params']['pressed']:
            self.pause()

    def on_gone(self, event):
        if event['params']['player'] in run.players:
            self.pause()

    def pause(self):
        if not self.over and not genie.ui.top_panel():
            self.open('PausePanel')
            genie.ui.focus(genie.scene.find('Resume'))          # seen at once, also without a mouse

    def on_give_up(self, event):
        genie.ui.back()
        genie.publish('give_up')

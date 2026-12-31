"""Pause, and the results at the end of a level."""
import genie
from genie import Behaviour
import scripts.platformer.level as level
import scripts.platformer.progress as progress


class GameMenu(Behaviour):
    def on_start(self):
        self.subscribe('pause', self.on_pause)
        self.subscribe('clicked_PauseButton', lambda e: self.pause())
        self.subscribe('clicked_Resume', lambda e: genie.ui.back())
        self.subscribe('clicked_Restart', lambda e: self.go(level.now.number))
        self.subscribe('clicked_Retry', lambda e: self.go(level.now.number))
        self.subscribe('clicked_Next', lambda e: self.go(level.now.number + 1))
        self.subscribe('clicked_Settings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Back', lambda e: genie.ui.back())
        self.subscribe('clicked_MainMenu', lambda e: genie.scene.load('scenes/menu.scene'))
        self.subscribe('level_done', self.on_level_done)
        self.subscribe('game_over', lambda e: self.open('GameOverPanel'))

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def go(self, number):
        genie.scene.load(progress.scene_of(number) if number <= progress.LEVELS else 'scenes/menu.scene')

    def on_pause(self, event):
        if event['params']['pressed']:
            self.pause()

    def pause(self):
        if not level.now.over and not genie.ui.top_panel():
            self.open('PausePanel')

    def on_level_done(self, event):
        result = event['params']
        genie.scene.find('ResultCoins').text.text = str(result['coins'])
        for i in range(1, 4):
            star = genie.scene.find('ResultStar' + str(i)).get_component('SpriteComponent')
            star.color = [1.0, 0.8, 0.2, 1.0] if i <= result['stars'] else [0.1, 0.1, 0.2, 0.6]
        self.open('ResultPanel')

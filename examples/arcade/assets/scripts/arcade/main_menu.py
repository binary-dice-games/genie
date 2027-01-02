"""The title screen and its panels: heroes, scores and settings."""
import genie
from genie import Behaviour
import scripts.arcade.brightness as brightness
import scripts.arcade.run as run
import scripts.arcade.scores as scores


class MainMenu(Behaviour):
    def on_start(self):
        self.subscribe('clicked_NewGame', lambda e: self.choose_heroes(False))
        self.subscribe('clicked_Continue', lambda e: self.choose_heroes(True))
        self.subscribe('clicked_Scores', lambda e: self.show_scores())
        self.subscribe('clicked_Settings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Back', lambda e: genie.ui.back())
        self.subscribe('clicked_Quit', lambda e: genie.app.quit())
        self.camera = genie.scene.find('Camera')
        genie.scene.find('Continue').get_component('UiButtonComponent').interactable = run.saved() is not None
        genie.ui.focus(genie.scene.find('NewGame'))     # seen at once, also without a mouse
        if run.ended:               # who has just played sees the scores first
            run.ended = False
            self.show_scores()

    def on_tick(self, dt):
        brightness.apply(self.camera)

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def choose_heroes(self, goes_on):
        genie.send(genie.scene.find('HeroesPanel'), 'begin', goes_on)
        self.open('HeroesPanel')

    def show_scores(self):
        best = scores.table()
        places = range(len(best))
        self.fill('ScorePlaces', [str(i + 1) for i in range(scores.MOST)])
        self.fill('ScoreNames', [best[i]['name'] for i in places])
        self.fill('ScoreHeroes', [best[i]['kind'].upper() for i in places])
        self.fill('ScoreLevels', [str(best[i]['level']) for i in places])
        self.fill('ScorePoints', [str(best[i]['points']) for i in places])
        self.open('ScoresPanel')

    def fill(self, name, lines):
        genie.scene.find(name).text.text = '\n'.join(lines)

"""The screen that shows every board, set of pieces or style of markers, a page
at a time. The settings open it: genie.send(panel, 'show', 'Pieces')."""
import genie
from genie import Behaviour
import scripts.chess.looks as looks

PLACES = 8          # options on a page: the buttons Pick0, Pick1...


class Picker(Behaviour):
    def on_start(self):
        self.what = 'Board'
        self.page = 0
        for i in range(PLACES):
            self.subscribe('clicked_Pick' + str(i), self.on_pick)
        self.subscribe('clicked_PagePrev', lambda e: self.turn(-1))
        self.subscribe('clicked_PageNext', lambda e: self.turn(1))
        self.subscribe('clicked_PickerBack', lambda e: genie.ui.close(self.object))

    def show(self, what):
        self.what = what
        self.names = looks.CHOICES[what][1]
        self.pages = (len(self.names) + PLACES - 1) // PLACES
        self.page = self.names.index(looks.chosen(what)) // PLACES
        self.refresh()
        genie.ui.open(self.object)

    def turn(self, step):
        self.page = (self.page + step) % self.pages
        self.refresh()

    def on_pick(self, event):
        i = int(event['params']['button'][4:])
        looks.choose(self.what, self.names[self.page * PLACES + i])
        self.refresh()
        genie.publish('looks_changed')

    def refresh(self):
        genie.scene.find('PickerTitle').text.text = self.what
        shown = self.names[self.page * PLACES:(self.page + 1) * PLACES]
        for i in range(PLACES):
            button = genie.scene.find('Pick' + str(i))
            button.visible = i < len(shown)
            if button.visible:
                name = shown[i]
                genie.scene.find('Pick' + str(i) + 'Picture').get_component('SpriteComponent').image = \
                    looks.preview(self.what, name)
                genie.scene.find('Pick' + str(i) + 'Name').text.text = looks.title(name)
                button.get_component('UiButtonComponent').normal_image = 'textures/ui.atlas#button-' + \
                    ('chosen' if name == looks.chosen(self.what) else 'normal')
        for name in ('PagePrev', 'PageNext', 'PageNumber'):
            genie.scene.find(name).visible = self.pages > 1
        genie.scene.find('PageNumber').text.text = str(self.page + 1) + ' / ' + str(self.pages)

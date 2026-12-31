"""Phones: larger buttons and windows. On a computer the interface stays as it is in
the scene."""
import genie
from genie import Behaviour, vec2

WINDOWS = {'GameMenuWindow': 1.6, 'ConfirmConcedeWindow': 1.6, 'ResultPanelWindow': 1.4,
           'SettingsPanelWindow': 1.4, 'CreditsPanelWindow': 1.4}
MENU = ['StartGame', 'OpenSettings', 'Credits', 'Quit']


class Phone(Behaviour):
    def on_start(self):
        if not genie.platform.mobile:
            return
        setattr(self.object.get_component('UiCanvasComponent'), 'match', 1.0)      # always 720 units high
        for name in WINDOWS:
            window = genie.scene.find(name)
            if window:
                window.pose.set_scale(WINDOWS[name], WINDOWS[name])
        if genie.scene.find('GameTitle'):
            for i in range(len(MENU)):
                self.button(MENU[i], vec2(-220, -100 + i * 108), vec2(220, -8 + i * 108), 38.0)
        else:
            self.button('MenuButton', vec2(10, 10), vec2(170, 78), 28.0)
            rect = genie.scene.find('Strength').get_component('UiRectComponent')
            rect.offset_min, rect.offset_max = vec2(8, 130), vec2(72, 700)

    def button(self, name, low, high, letters):
        button = genie.scene.find(name)
        rect = button.get_component('UiRectComponent')
        rect.offset_min, rect.offset_max = low, high
        button.find_child('Label').text.font_size = letters

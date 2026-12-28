"""The main menu and the screen for joining a game."""
import genie
from genie import Behaviour
import scripts.chess.session as session


class MainMenu(Behaviour):
    def on_start(self):
        self.connecting = False
        self.subscribe('clicked_LocalGame', lambda e: self.play('local'))
        self.subscribe('clicked_HostGame', lambda e: self.play('host'))
        self.subscribe('clicked_JoinGame', lambda e: self.open('JoinPanel'))
        self.subscribe('clicked_OpenSettings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Quit', lambda e: genie.app.quit())
        self.subscribe('clicked_Connect', self.on_connect)
        self.subscribe('clicked_JoinBack', self.on_join_back)
        self.subscribe('session_ended', self.on_session_ended)
        genie.scene.find('Notice').text.text = session.notice
        session.notice = ''

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def play(self, mode):
        session.mode = mode
        genie.scene.load('scenes/game.scene')

    # -- Joining --------------------------------------------------------------

    def say(self, text):
        genie.scene.find('JoinNote').text.text = text

    def on_connect(self, event):
        # The text field keeps the address in this setting (its binding).
        address = genie.settings.get('chess.address', '').strip()
        if self.connecting:
            return
        if not address:
            self.say("Type your opponent's address first.")
            return
        session.mode = 'join'
        try:
            genie.multiplayer.connect(address, session.PORT)
        except RuntimeError:
            self.say('That is not an address.')
            return
        # Once connected the engine loads the scene of the host by itself.
        self.connecting = True
        self.say('Connecting...')

    def on_session_ended(self, event):
        if self.connecting:
            self.connecting = False
            reason = event['params']['reason']
            if reason.startswith('rejected'):
                self.say('They cannot let you in (' + reason[10:] + ').')
            else:
                self.say('Nobody answered at that address.')

    def on_join_back(self, event):
        if self.connecting:
            self.connecting = False
            genie.multiplayer.disconnect()
        self.say('')
        genie.ui.back()

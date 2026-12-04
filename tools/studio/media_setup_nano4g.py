"""Nano 4G setup controls for Apple Disk Mode, installed Linnet Link and recovery."""
from pathlib import Path

from PySide6.QtCore import Qt
from PySide6.QtWidgets import QDialog, QFileDialog, QInputDialog

from tools.studio import installer
from tools.studio.nano4_native_media import is_stock_nano
from tools.studio.targets import ROOT, TARGETS
from .media_widgets import ComboBox, box, button, label


TARGET = 'nano4g-n58s'


def nano_link_mode(connection):
    if not connection or connection.get('transport') != 'nano4-native':
        return None
    identity = connection.get('identity', {})
    if identity.get('target_id') != TARGET:
        return None
    if identity.get('image_kind') == 'os' and connection.get('native_storage') and connection.get('native_installation_id'):
        return 'os'
    if identity.get('image_kind') == 'boot' and connection.get('native_recovery'):
        return 'recovery'
    return None


def build_nano_setup(window, card, layout):
    window.nano_setup_panel, panel = card(layout)
    panel.addWidget(label('Nano software', 'cardTitle'))
    actions = (
        ('nano_native_install_button', 'Install Linnet OS…', window.install_nano_native, 'primary'),
        ('nano_native_install_resume_button', 'Resume Nano installation…', window.resume_nano_native_install, None),
        ('nano_native_update_resume_button', 'Check interrupted Nano update…', window.resume_nano_native_update, None),
        ('nano_native_recovery_button', 'Open Nano recovery', window.open_nano_native_recovery, None),
        ('nano_native_repair_button', 'Repair Nano OS…', window.repair_nano_native, 'primary'),
        ('nano_native_repair_resume_button', 'Check interrupted Nano repair…', window.resume_nano_native_repair, None),
        ('nano_native_remove_resume_button', 'Continue removing Linnet…', window.resume_nano_native_remove, None),
    )
    for name, title, handler, style in actions:
        action = button(title, handler, style)
        setattr(window, name, action)
        panel.addWidget(action, 0, Qt.AlignLeft)
        action.hide()
    window.nano_setup_panel.hide()


class Nano4gSetup:
    def update_nano_setup(self, mode, selected_setup):
        link = self.link_connection or {}
        identity = self.identity or {}
        stock = self.device_connected and is_stock_nano(identity) and not link
        stock_setup_available = not TARGETS[TARGET].get('stock_install_blocker')
        installation = None
        if mode == 'os':
            installation = link['native_installation_id']
        elif mode == 'recovery':
            recovery = link.get('native_recovery_state') or {}
            if recovery.get('root_selected'):
                installation = recovery['installation_id']
        elif identity.get('native_target_id') == TARGET and self.device_connected:
            installation = identity.get('native_installation_id') or (
                ((self.review or {}).get('linnet') or {}).get('installation_id'))
        self._native_initial_pending = []
        self._native_update_pending = []
        self._native_repair_pending = []
        self._native_removal_pending = []
        if stock_setup_available and not self.busy and (stock or installation or selected_setup):
            from tools.studio.nano4_native_setup import pending
            if selected_setup:
                # The device picker already matched this transaction to a live USB port.
                self._native_initial_pending = [selected_setup]
            else:
                try:
                    self._native_initial_pending = pending(installation_id=installation, apple=stock,
                        disk_serial=identity.get('disk_serial') if stock else None)
                except (OSError, ValueError):
                    pass
        if not self.busy and mode and installation:
            from tools.studio import nano4_native_repair
            try:
                self._native_repair_pending = [r for r in nano4_native_repair.pending()
                                               if r['installation_id'] == installation]
            except (OSError, ValueError):
                pass
            if mode == 'os':
                from tools.studio import nano4_native_update
                try:
                    self._native_update_pending = [r for r in nano4_native_update.pending()
                                                   if r['installation_id'] == installation]
                except (OSError, ValueError):
                    pass
            else:
                from tools.studio import nano4_native_remove
                try:
                    self._native_removal_pending = nano4_native_remove.pending(installation_id=installation)
                except (OSError, ValueError):
                    pass
        if self._native_removal_pending:
            self.support_status.setText('Continue removing Linnet to finish returning to Apple software.')
        actions = (
            (self.nano_native_install_button, stock and stock_setup_available and not self._native_initial_pending),
            (self.nano_native_install_resume_button, self._native_initial_pending),
            (self.nano_native_recovery_button, mode == 'os'),
            (self.nano_native_update_resume_button, self._native_update_pending),
            (self.nano_native_repair_button, mode == 'recovery' and installation and not self._native_removal_pending),
            (self.nano_native_repair_resume_button, self._native_repair_pending),
            (self.nano_native_remove_resume_button, self._native_removal_pending),
        )
        for action, available in actions:
            action.setVisible(bool(available))
            action.setEnabled(bool(available) and not self.busy and not self.publication_recovery_pending)
        self.nano_setup_panel.setVisible(any(available for _, available in actions))

    def install_nano_native(self):
        if (self.busy or not self.nano_native_install_button.isEnabled() or
                not self.device_connected or not is_stock_nano(self.identity) or self.link_connection):
            return
        from tools.studio import nano4_native_initial, nano4_stock
        path = ROOT / nano4_native_initial.BUNDLED_INSTALL
        if not path.is_file():
            path, _ = QFileDialog.getOpenFileName(self, 'Choose Linnet OS for Nano',
                str(Path.home() / 'Downloads'), 'Nano installation ZIP (*.zip)')
            if not path:
                return
        try:
            package = nano4_native_initial.load(path)
            if package['identity']['os']['profile'] != 'release':
                raise ValueError('Choose Nano User firmware for installation. You can change builds afterward.')
        except (OSError, ValueError, RuntimeError) as error:
            self.show_error(str(error))
            return
        if not self.dialog('Install Linnet OS',
                'Linnet will be the only startup system on this Nano. Choose Remove Linnet in '
                'Media Manager to return to Apple software.\n\n'
                'Setup keeps the existing media volume. Back up your files first. '
                'Using Restore in Apple software erases the iPod.\n\n'
                'Keep USB connected until Media Manager verifies startup.', 'Install Linnet OS'):
            return
        identity = dict(self.identity)
        self.work('nano_native_install', lambda: nano4_stock.install(path, identity,
            expected_sha256=package['sha256'], progress=self.events.progress.emit,
            instruction=self.events.setup_instruction.emit, cancelled=self.stop_event.is_set),
            'Preparing Nano installation…')

    def _choose_nano_transaction(self, title, choices):
        if not choices:
            return None
        if len(choices) == 1:
            return choices[0]
        dialog = QDialog(self)
        dialog.setWindowTitle(title)
        layout = box(dialog, margins=(24, 24, 24, 24))
        layout.addWidget(label('Choose the saved operation for this Nano.'))
        picker = ComboBox()
        for item in choices:
            picker.addItem(item['label'], item)
        layout.addWidget(picker)
        layout.addWidget(button('Continue', dialog.accept, 'primary'))
        return picker.currentData() if dialog.exec() == QDialog.Accepted else None

    def resume_nano_native_install(self):
        if self.busy or not self.nano_native_install_resume_button.isEnabled():
            return
        from tools.studio.nano4_native_setup import resume
        selected = self._choose_nano_transaction('Resume Nano installation', self._native_initial_pending)
        if selected:
            self.work('nano_native_install', lambda: resume(selected['transaction'],
                progress=self.events.progress.emit, instruction=self.events.setup_instruction.emit,
                cancelled=self.stop_event.is_set), 'Resuming Nano installation…')

    def resume_nano_native_remove(self):
        if self.busy or not self.nano_native_remove_resume_button.isEnabled():
            return
        from tools.studio.nano4_native_remove import resume
        selected = self._choose_nano_transaction('Continue removing Linnet', self._native_removal_pending)
        if selected:
            self.work('uninstall', lambda: resume(selected['transaction'],
                progress=self.events.progress.emit, instruction=self.events.setup_instruction.emit),
                'Continuing removal. Keep your Nano connected…')

    def update_nano_native(self):
        if (self.busy or not self.link_build_button.isEnabled() or self.publication_recovery_pending or
                nano_link_mode(self.link_connection) != 'os'):
            return
        from tools.studio import nano4_native_update
        candidates = {
            label: ROOT / resource for label, resource in (
                ('User firmware', nano4_native_update.BUNDLED_UPDATE),
                ('Developer firmware', nano4_native_update.BUNDLED_DEVELOPER_UPDATE))
            if (ROOT / resource).is_file()
        }
        custom = 'Choose a firmware ZIP…'
        if candidates:
            choice, accepted = QInputDialog.getItem(self, 'Change Nano firmware', 'Firmware',
                [*candidates, custom], 0, False)
            if not accepted:
                return
            path = candidates.get(choice)
        else:
            path = None
        if path is None:
            path, _ = QFileDialog.getOpenFileName(self, 'Choose Nano firmware',
                str(Path.home()/'Downloads'), 'Nano OS update ZIP (*.zip)')
            if not path:
                return
        try:
            package, _ = nano4_native_update.load(path)
            nano4_native_update.require_matching_recovery(package, self.link_connection)
        except (OSError, ValueError, RuntimeError) as error:
            self.show_error(str(error))
            return
        if package['manifest']['sha256'] == self.link_connection['identity']['image_sha256']:
            self.dialog('Nano OS', 'Your Nano is already running this build.', 'Close', cancel=False)
            return
        profile = installer.BUILD_LABELS[package['profile']]
        switching = self.link_connection['identity']['profile'] != package['profile']
        title = f'Switch to {profile}' if switching else f'Update {profile}'
        if not self.dialog(title,
            f'Install {profile} and restart your Nano?\n\n'
            'Your media and settings are kept. '
            'Media Manager will verify the installation and check startup. '
            'Keep USB connected until verification finishes.', title):
            return
        connection = dict(self.link_connection)
        self.work('nano_native_update', lambda: nano4_native_update.install(path,connection,
            expected_sha256=package['sha256'],progress=self.events.progress.emit,
            cancelled=self.stop_event.is_set), 'Preparing Nano firmware update…')

    def resume_nano_native_update(self):
        if self.busy or not self.nano_native_update_resume_button.isEnabled():
            return
        from tools.studio.nano4_native_update import resume
        selected = self._choose_nano_transaction('Check interrupted Nano update', self._native_update_pending)
        if not selected:
            return
        if not self.dialog('Check interrupted Nano update',
            'Check this saved update and restart if the Nano has finished verifying it?\n\n'
            'Media Manager will match the connected installation and check startup. Keep USB connected.',
            'Check update'):
            return
        connection = dict(self.link_connection)
        self.work('nano_native_update',lambda: resume(selected['transaction'],connection,
            progress=self.events.progress.emit,cancelled=self.stop_event.is_set),'Checking saved native update…')

    def open_nano_native_recovery(self):
        if self.busy or not self.nano_native_recovery_button.isEnabled():
            return
        from tools.studio.nano4_native_cycle import open_recovery
        connection = dict(self.link_connection)
        self.work('nano_native_recovery',lambda:open_recovery(connection,
            progress=self.events.progress.emit,cancelled=self.stop_event.is_set),'Opening Nano recovery...')

    def repair_nano_native(self):
        if self.busy or not self.nano_native_repair_button.isEnabled():
            return
        from tools.studio import nano4_native_repair, nano4_native_update
        path, _ = QFileDialog.getOpenFileName(self, 'Choose Nano recovery OS',
            str(Path.home()/'Downloads'), 'Native Nano update ZIP (*.zip)')
        if not path:
            return
        try:
            package, _ = nano4_native_update.load(path)
            nano4_native_update.require_matching_recovery(package, self.link_connection['native_recovery_state'])
        except (OSError, ValueError, RuntimeError) as error:
            self.show_error(str(error))
            return
        if not self.dialog('Repair Nano OS',
            'Install this OS through the connected recovery image and verify startup?\n\n'
            'Keep USB connected. Media Manager will ask you to unlock Hold after the replacement is verified.',
            'Repair OS'):
            return
        connection = dict(self.link_connection)
        self.work('nano_native_repair', lambda: nano4_native_repair.install(path, connection,
            expected_sha256=package['sha256'], progress=self.events.progress.emit,
            cancelled=self.stop_event.is_set), 'Checking Nano recovery…')

    def resume_nano_native_repair(self):
        if self.busy or not self.nano_native_repair_resume_button.isEnabled():
            return
        from tools.studio.nano4_native_repair import resume
        selected = self._choose_nano_transaction('Check interrupted Nano repair', self._native_repair_pending)
        if not selected:
            return
        connection = dict(self.link_connection)
        self.work('nano_native_repair', lambda: resume(selected['transaction'],connection,
            progress=self.events.progress.emit, cancelled=self.stop_event.is_set), 'Checking saved Nano repair…')

    def _complete_nano_setup(self, result):
        self.transition_device(None, reset=True)
        self.show_progress(result['summary'])
        self.discover()

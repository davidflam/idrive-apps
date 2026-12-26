# SPDX-License-Identifier: GPL-3.0-or-later
import io
import json
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

import map_resolution


LOG = '''
cluster_target panel: the map on the whole cluster, 1536x576 (experimental)
render: map layer on panel (1920x720), quad 1920x720 at 0,0, sent at 1536x576 (scale 125%), with stats
render: map performance: stats 1, scale 125%, adaptive 0, profile 1, fixed fps 24, gpu 1
render: adaptive map 125% -> 150%, 23.1 fps, 80.0 KiB/frame
compositor: the map is drawn unsharpened: shader did not compile
always_packed = 0
map_rd = 1
tex_size = private_setting
map_rd = 1private
private navigation text that must never be copied
'''


class ResolutionTest(unittest.TestCase):
    def test_plain_log_reports_effective_resolution_without_raw_text(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/'journal.log'
            path.write_text(LOG)
            result = map_resolution.audit(path)
        self.assertEqual(result['input']['kind'], 'plain')
        self.assertTrue(result['assessment']['downscaling_observed'])
        self.assertFalse(result['assessment']['native_1920x720_observed'])
        self.assertAlmostEqual(result['assessment']['minimum_pixel_ratio'], .64)
        self.assertEqual(result['evidence']['sharpen'], {'status': 'failed', 'explicit_failures': 1})
        self.assertEqual(result['evidence']['config_values']['map_rd'], {'1': 1})
        self.assertNotIn('private', json.dumps(result))

    def test_archive_and_native_packed_layer(self):
        native = ('render: map layer on panel (1920x720), quad 1920x720 at 0,0, '
                  'every update packed (always_packed), with stats, source 1920x720, texture 1920x720, sharpen requested 0\n')
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/'logs.tar.gz'
            with tarfile.open(path, 'w:gz') as archive:
                for name, body in [('kept-journal.log', native), ('etc/features.conf', 'always_packed = 1\n')]:
                    data = body.encode()
                    info = tarfile.TarInfo(name)
                    info.size = len(data)
                    archive.addfile(info, io.BytesIO(data))
            result = map_resolution.audit(path)
        self.assertEqual(result['input']['kind'], 'tar')
        self.assertEqual(result['input']['members_scanned'], 2)
        self.assertTrue(result['assessment']['native_1920x720_observed'])
        self.assertFalse(result['assessment']['downscaling_observed'])
        self.assertTrue(result['evidence']['map_layers'][0]['always_packed'])
        self.assertEqual(result['evidence']['sharpen']['status'], 'not_observable')

    def test_target_size_alone_cannot_prove_native_texture(self):
        report = map_resolution.Audit()
        report.add('render: map layer on panel (1920x720), quad 1920x720 at 0,0')
        self.assertFalse(report.result('plain', 1)['assessment']['native_1920x720_observed'])
        report.add('render: map layer on panel (1920x720), quad 1920x646 at 0,0, '
                   'source 1920x720, texture 1920x720, sharpen requested 0')
        result = report.result('plain', 1)
        self.assertTrue(result['assessment']['quad_resampling_observed'])
        self.assertTrue(result['assessment']['native_1920x720_observed'])

    def test_legacy_stepped_panel(self):
        report = map_resolution.Audit()
        report.add("waze: SPS from avb: High (profile_idc 100) level 4.2, 1920x720, pic_order_cnt_type 0")
        report.add("render: map on the whole panel, quad 1920x646 at 0,0")
        report.add("render: the map under the readouts not sent: 36 rects, 72192 of the frame's 1920x720 pixels")
        result = report.result('plain', 1)
        self.assertTrue(result['assessment']['resampling_inferred_from_cover'])
        self.assertFalse(result['assessment']['downscaling_observed'])
        self.assertEqual(result['evidence']['avb_sps'][0]['width'], 1920)
        self.assertEqual(result['evidence']['cover'][0]['pixels'], 72192)

    def test_cli_emits_json(self):
        with tempfile.NamedTemporaryFile(mode='w') as source:
            source.write('cluster_target panel: the map on the whole cluster, 1920x720\n')
            source.flush()
            run = subprocess.run(['python3', map_resolution.__file__, source.name],
                                 text=True, capture_output=True, check=True)
        self.assertTrue(json.loads(run.stdout)['assessment']['native_1920x720_observed'])


if __name__ == '__main__':
    unittest.main()

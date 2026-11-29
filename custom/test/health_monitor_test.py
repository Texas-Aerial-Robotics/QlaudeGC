"""Unit tests for the pure parts of res/health/health_monitor.py (runs anywhere, no ROS needed).

    python custom/test/health_monitor_test.py
"""

import importlib.util
import os
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location('health_monitor', os.path.join(HERE, '..', 'res', 'health', 'health_monitor.py'))
hm = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(hm)


class HealthMonitorTest(unittest.TestCase):
    def test_topics_env(self):
        self.assertEqual(hm.parse_topics_env('/a hz\n/b presence\n\nbad\n/a presence\n/c'),
                         [('/a', 'hz'), ('/b', 'presence'), ('/c', 'hz')])

    def test_blocked_and_heavy(self):
        for t in ('/camera/image_raw', '/camera/image_raw/compressed', '/camera/camera_info', '/Laser_map',
                  '/cloud_registered', '/cloud_registered_body'):
            self.assertTrue(hm.is_blocked(t), t)
        self.assertFalse(hm.is_blocked('/unilidar/cloud'))
        self.assertTrue(hm.is_heavy('/unilidar/cloud', 'sensor_msgs/msg/PointCloud2'))
        self.assertTrue(hm.is_heavy('/rosout', 'rcl_interfaces/msg/Log'))
        self.assertFalse(hm.is_heavy('/dice_coords', 'dice_msgs/msg/DiceArray'))

    def test_queue_depth(self):
        self.assertEqual(hm.queue_depth(0), 50)
        self.assertEqual(hm.queue_depth(4), 5)
        self.assertEqual(hm.queue_depth(250), 100)
        self.assertEqual(hm.queue_depth(100000), 400)

    def test_iw_link(self):
        out = hm.parse_iw_link('Connected to aa:bb:cc:dd:ee:ff (on wlP1p1s0)\n'
                               '\tSSID: tar-ravc\n\tfreq: 5180\n\tsignal: -58 dBm\n'
                               '\ttx bitrate: 433.3 MBit/s VHT-MCS 9 80MHz short GI VHT-NSS 1\n')
        self.assertEqual(out, {'ssid': 'tar-ravc', 'dbm': -58.0, 'rate': '433.3 MBit/s VHT-MCS 9 80MHz short GI VHT-NSS 1'.split(' MCS')[0]})
        self.assertEqual(hm.parse_iw_link('Not connected.\n'), {})

    def test_proc_net_wireless(self):
        text = ('Inter-| sta-|   Quality        |   Discarded packets\n'
                ' face | tus | link level noise |  nwid  crypt\n'
                'wlP1p1s0: 0000   52.  -58.  -256        0      0\n')
        self.assertEqual(hm.parse_proc_net_wireless(text), {'wlP1p1s0': -58.0})

    def test_nmcli(self):
        text = 'wlP1p1s0:wifi:connected:tar-ravc\neth0:ethernet:connected:Wired\nwlan1:wifi:disconnected:\n'
        self.assertEqual(hm.parse_nmcli_dev_status(text), {'wlP1p1s0': 'tar-ravc'})

    def test_systemctl_show(self):
        text = ('Id=point-lio.service\nLoadState=loaded\nActiveState=active\nSubState=running\nNRestarts=2\n'
                'ActiveEnterTimestampMonotonic=100000000\n\n'
                'Id=l2-imu-corrector.service\nLoadState=loaded\nActiveState=inactive\nSubState=dead\nNRestarts=0\n'
                'ActiveEnterTimestampMonotonic=0\n\n'
                'Id=nope.service\nLoadState=not-found\nActiveState=inactive\nSubState=dead\n')
        units = hm.parse_systemctl_show(text)
        self.assertEqual(len(units), 3)
        e = hm.service_entry(units[0], 160.0)
        self.assertEqual(e, {'n': 'point-lio', 'load': 'loaded', 'a': 'active', 's': 'running', 'r': 2, 'since': 60.0})
        e = hm.service_entry(units[1], 160.0)
        self.assertEqual(e['a'], 'inactive')
        self.assertNotIn('since', e)
        self.assertEqual(hm.service_entry(units[2], 160.0)['load'], 'not-found')

    def test_rate_window(self):
        w = hm.RateWindow(windows=2)
        self.assertIsNone(w.hz())
        w.add(500, 2.0)
        self.assertAlmostEqual(w.hz(), 250.0)
        w.add(0, 2.0)
        self.assertAlmostEqual(w.hz(), 125.0)
        w.add(0, 2.0)
        self.assertAlmostEqual(w.hz(), 0.0)

    def test_cpu_times(self):
        busy, total = hm.cpu_times('cpu  100 0 50 800 50 0 0 0 0 0')
        self.assertEqual((busy, total), (150, 1000))


if __name__ == '__main__':
    unittest.main()

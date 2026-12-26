"""Saved cache layouts are the generated ones, fit, and use the same keys everywhere."""

from pathlib import Path
import json
import gc
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
PROBE = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else Path.home() / "build/reinventing-the-wheel/release/tests/VisualizerSessionProbe"
sys.path.append(str(ROOT / "visualizer-v2"))
import circuit_backend  # Preload the isolated build before server adds the live module path.
import recalculate_layouts
import server


class CacheLayoutTest(unittest.TestCase):
    def assert_geometry(self, layout, aspects, parent_aspect):
        self.assertEqual(set(layout), set(aspects))
        boxes = {}
        for name, placement in layout.items():
            x, y = placement["rel_pos"]
            width = placement["rel_width"]
            height = width * aspects[name] / parent_aspect
            self.assertGreaterEqual(min(x, y), 0, name)
            self.assertLessEqual(max(x + width, y + height), 1, name)
            boxes[name] = (x, y, width, height)
        for name, (x, y, width, height) in boxes.items():
            for other, (ox, oy, ow, oh) in boxes.items():
                if name >= other:
                    continue
                self.assertTrue(x + width <= ox or ox + ow <= x or
                                y + height <= oy or oy + oh <= y, (name, other))
        return boxes

    def test_registered_scenarios_use_the_generated_layout(self):
        manager = server.LayoutManager(ROOT / "visualizer-v2/layout.json")
        for test, alias in (("CacheComponentScenarioTest", "cache-read-hit"),
                            ("CacheDirectMappedScenarioTest", "cache-direct-mapped"),
                            ("CacheScalableScenarioTest", "cache-scalable-two-way")):
            with self.subTest(scenario=alias):
                root = server.scenario_topology(test)
                children = list(root.get_children())
                aspects = {child.get_name(): manager.aspect_for_component(child) for child in children}
                key = server.scenario_layout_key(alias, root)
                parent_aspect = manager.aspect_for_component(root, scenario_key=key, is_root=True)
                layout = server._layered_graph_layout(
                    *recalculate_layouts.layout_arguments(manager, root, children, key))
                boxes = self.assert_geometry(layout, aspects, parent_aspect)
                # The controller drives the stores to its right.
                stores = [box for name, box in boxes.items() if "_STORE_" in name]
                self.assertGreaterEqual(len(stores), 2)
                controller_box = boxes["CONTROLLER"]
                self.assertLess(controller_box[0] + controller_box[2], min(box[0] for box in stores))
                saved = {
                    child.get_name(): manager.get_child_layout_for_component(
                        root, child.get_name(), scenario_key=key, is_root=True)
                    for child in children
                }
                self.assertEqual({name: (item["rel_pos"], item["rel_width"]) for name, item in saved.items()},
                                 {name: (item["rel_pos"], item["rel_width"]) for name, item in layout.items()})
                controller = next(child for child in children if child.get_name() == "CONTROLLER")
                self.assertTrue({"ADDRESS_PATH", "PHASES"} <=
                                {child.get_name() for child in controller.get_children()})
                for component in (controller, *[child for child in controller.get_children()
                                                if child.get_name() in {"ADDRESS_PATH", "PHASES"}]):
                    subchildren = list(component.get_children())
                    saved = {child.get_name(): manager.get_child_layout_for_component(component, child.get_name())
                             for child in subchildren}
                    subaspects = {child.get_name(): manager.aspect_for_component(child) for child in subchildren}
                    self.assert_geometry(saved, subaspects, manager.aspect_for_component(component))

    def test_two_level_scenario_has_both_caches_and_ram(self):
        root = server.scenario_topology("CacheTwoLevelScenarioTest")
        children = {child.get_name() for child in root.get_children()}
        self.assertTrue({"CACHE", "LOWER_CACHE", "BACKING"} <= children)
        manager = server.LayoutManager(ROOT / "visualizer-v2/layout.json")
        key = server.scenario_layout_key("cache-two-level", root)
        for name in ("CACHE", "LOWER_CACHE", "BACKING"):
            self.assertIsNotNone(manager.get_child_layout_for_component(
                root, name, scenario_key=key, is_root=True))

    def test_native_and_portable_cache_layout_keys_agree(self):
        with tempfile.TemporaryDirectory() as directory:
            native = server.CircuitSession(
                "cache-read-hit", server.LayoutManager(Path(directory) / "layout.json"))
            native_keys = {
                item["id"]: item.get("layoutType", item["type"])
                for item in native.topology_response()["components"]
                if item["type"].startswith("Cache")
            }
            del native
            gc.collect()
            portable = json.loads(subprocess.check_output(
                [str(PROBE), "topology", "CacheComponentScenarioTest", "cache-read-hit"], text=True))
            portable_keys = {
                item["id"]: item.get("layoutType", item["type"])
                for item in portable["components"]
                if item["type"].startswith("Cache")
            }
            self.assertEqual(native_keys, portable_keys)


if __name__ == "__main__":
    unittest.main()

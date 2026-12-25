"""Fast contract checks for semantic visualizer component colors."""

from colorsys import rgb_to_hsv
import importlib.util
import json
from pathlib import Path

from palette import DEFAULT_COMPONENT_COLOR, PREFIX_COLORS, TYPE_COLORS, color_for_layout_type


LAYOUT_PATH = Path(__file__).resolve().parents[2] / "visualizer-v2" / "layout.json"
TYPE_LAYOUTS = json.loads(LAYOUT_PATH.read_text(encoding="utf-8"))["type_layouts"]


TOOL_PATH = Path(__file__).resolve().parents[2] / "tools" / "assign-palette.py"
spec = importlib.util.spec_from_file_location("assign_palette", TOOL_PATH)
assign_palette = importlib.util.module_from_spec(spec)
spec.loader.exec_module(assign_palette)
effective_color = color_for_layout_type


def hue(color: list[int]) -> float:
    return rgb_to_hsv(*(channel / 255 for channel in color[:3]))[0]


def circular_hue_distance(left: list[int], right: list[int]) -> float:
    delta = abs(hue(left) - hue(right))
    return min(delta, 1 - delta)


def main() -> None:
    # Native Python and the static WASM worker consume this same palette data.
    assert TYPE_COLORS["Rewire"] == (100, 116, 139, 190)
    assert PREFIX_COLORS["BitSplitter<"] == (124, 58, 237, 190)

    # Related components keep a nearby hue.
    assert circular_hue_distance(
        color_for_layout_type("Mux<2,1>"),
        color_for_layout_type("Mux<8,1>"),
    ) < 0.1
    for width in (8, 16, 32):
        for adder in ("RippleCarryAdder", "ParallelPrefixAdder"):
            assert circular_hue_distance(
                color_for_layout_type("HalfAdder"),
                color_for_layout_type(f"{adder}<{width}>"),
            ) < 0.1
    assert circular_hue_distance(
        color_for_layout_type("SRLatch"),
        color_for_layout_type("DFlipFlop"),
    ) < 0.1

    # Structural parent-child pairs must not collapse to the same fill.
    for parent, child in (
        ("FullAdder", "HalfAdder"),
        ("Mux<8,1>", "Mux<2,1>"),
        ("Register<32>", "FlipFlopCell"),
        ("RegisterFile32x32", "RegisterFileStorageBank<32,31>"),
        ("RegisterFileStorageBank<32,31>", "Register<32>"),
        ("FFMemory8", "FlipFlopCell"),
        ("FFStorageBank<8,4>", "FFWord<8>"),
        ("SRAM<8>", "SRAMStorageBank<8,4>"),
        ("RV32IFiveStageCore", "RV32IExecuteStage"),
        ("RV32IMFiveStageCore", "RV32IMExecuteStage"),
        ("RV32IMExecuteStage", "MulDivUnit<32>"),
        ("MulDivUnit<32>", "Multiplier<32>"),
        ("MulDivUnit<32>", "Divider<32>"),
        ("ComputerSystem", "RV32IMFiveStageCore"),
        ("ComputerSystem", "MemorySubsystem"),
        ("TimerDevice", "ClockedCounter<32>"),
        ("LedPanel", "ClockedCounter<32>"),
    ):
        assert effective_color(parent) != effective_color(child)

    # Every concrete type in the layout catalog has a semantic color. The two
    # base framework types intentionally retain the neutral fallback.
    neutral_types = {
        layout_type
        for layout_type in TYPE_LAYOUTS
        if effective_color(layout_type) == list(DEFAULT_COMPONENT_COLOR)
    }
    assert neutral_types == {"Component", "IOComponent"}, neutral_types

    for layout_type in TYPE_LAYOUTS:
        color = effective_color(layout_type)
        assert len(color) == 4
        assert all(
            isinstance(channel, int) and 0 <= channel <= 255
            for channel in color
        )

    # The palette is the one source of colors: a saved color would hide it.
    # Only an entry arranged by hand may carry its own.
    layouts = json.loads(LAYOUT_PATH.read_text(encoding="utf-8"))
    entries = [*layouts["type_layouts"].items(), *layouts["root_layouts"].items(),
               *(item for profile in layouts["profile_layouts"].values() for item in profile.items())]
    assert not [name for name, entry in entries if "color" in entry and entry.get("layout_mode") != "manual"]

    # A family is drawn in a tone of its role (ROLES in assign-palette.py),
    # readable under a white title and away from every signal color.
    tones = {role: {tone for band in bands for tone in band}
             for role, bands in assign_palette.role_tones().items()}
    for layout_type in TYPE_LAYOUTS:
        role = assign_palette.role(assign_palette.node(layout_type))
        assert role is not None, f"{layout_type}: add its family to ROLES in tools/assign-palette.py"
        color = tuple(effective_color(layout_type)[:3])
        if role in tones:
            assert color in tones[role], (layout_type, role, color)
    # No prefix hides a later one.
    prefixes = list(PREFIX_COLORS)
    assert not [(first, second) for index, first in enumerate(prefixes) for second in prefixes[index + 1:]
                if second.startswith(first)]

    # Width-specialized routing helpers remain recognizable families.
    assert color_for_layout_type("BitSplitter<1>") == color_for_layout_type(
        "BitSplitter<32>"
    )
    assert color_for_layout_type("BitSplitter<32>") != color_for_layout_type(
        "BitJoiner<32>"
    )
    for family in ("FFArray", "FFMemory"):
        for width in (8, 16, 32):
            assert color_for_layout_type(f"{family}{width}") == color_for_layout_type(f"{family}8")
            assert color_for_layout_type(f"{family}{width}") != list(DEFAULT_COMPONENT_COLOR)
    # Layout-only specializations retain their hardware family's color.
    for family, suffix in (("Decoder<5>", ""), ("Decoder<5,zero-disabled>", ""),
                           *((f"RV32I{stage}PipelineRegister", "<compact>")
                             for stage in ("IFID", "IDEX", "EXMEM", "MEMWB")),
                           ("RV32IMemoryLanes", "DataOnly"),
                           ("RV32IMemoryAddress", "DataOnly")):
        assert color_for_layout_type(family + suffix) == color_for_layout_type(family)
    assert color_for_layout_type(
        "RV32IBitPatternMatcher<mask=0xffffffff,value=0x00000073>"
    ) == color_for_layout_type("RV32IBitPatternMatcher")
    for family in ("MultiplyStep", "DivideStep", "ClockedCounter", "SynchronousFifo", "TwoPortMemoryArbiter"):
        assert color_for_layout_type(f"{family}<4>[layout-example]") == color_for_layout_type(f"{family}<32>")
        assert color_for_layout_type(f"{family}<32>") != list(DEFAULT_COMPONENT_COLOR)
    for family in ("RV32IBranchPredictor", "RV32IPredictionEntry"):
        assert color_for_layout_type(family+'[layout-example]') == color_for_layout_type(family)


if __name__ == "__main__":
    main()

for kind in ("AddressRouter<32>", "FramebufferDisplay"):
    assert color_for_layout_type(kind+"[config-test]") == color_for_layout_type(kind)

"""RV32I floorplans: datapaths, pipeline payloads and numeric control lanes.

Geometry only; the simulator hierarchy and all real wires remain unchanged.
Slots include room for child pins, and use the actual child aspect (including
mixed-fidelity profiles). Unrecognized topologies use the graph-layout fallback.
"""
import math
import re

REVISION = "rv32i-stages-v2"
AUTOMATIC_REVISION = "rv32i-single-cycle-auto-v3"
BLOCKS_REVISION = "rv32i-blocks-v4"
ALU_AUTOMATIC_REVISION = "word-alu-auto-v1"
SINGLE_CYCLE_REVISION = "rv32i-single-cycle-stage-order-v3-store-intent"
ADVANCED_REVISION = "rv32i-advanced-grouping-v2"
ALU_AUTOMATIC_TYPES = {
    "RV32IALU", "RV32IALUAddSub", "RV32IALULogic", "RV32IALUShifter", "RV32IALUControl",
    "RV32IALUCompare", "RV32IALUResultSelect", "ALUControlDecoder", "ZeroDetect<32>",
}
BLOCK_TYPES = {
    "Decoder<5>",
    "Mux<2,4>", "Mux<2,32>",
    "RV32IDecodeControlField",
    "RV32IALUAddSub", "ZeroDetect<32>", "RV32IALUCompare",
    "RV32IDecodeControlUnit", "RV32IInstructionRecognition", "RV32IDecodeControlSignals",
    "RV32IDecodeControlField", "RV32IMemoryAlignmentUnit",
    "RV32IMemoryLanes", "RV32IMemoryAddress", "RV32ILoadExtender", "RV32ILoadByte",
    "RV32IMemoryLanesDataOnly", "RV32IMemoryAddressDataOnly", "RV32IFetchRequest",
    "Incrementer<32,4>", "RV32IWritebackBypass",
    "RV32IByteWriteMask", "RV32IMemoryRequest", "RV32IRequestTagMatch",
    "RV32IExecutionControlStatusUnit", "RV32IStatusPriority",
    # Ancestors must refit their changed child proportions too.
    "RV32ISingleCycleDecodeStage", "RV32ISingleCycleMemoryStage", "RV32IDecodeStage",
    "RV32IFiveStageCore", "RV32ISingleCycleCore", "RV32ISingleCycleFetchStage",
}
AUTOMATIC_TYPES = {
    *ALU_AUTOMATIC_TYPES,
    "RV32IForwardingUnit", "RV32IHazardDetectionUnit", "RV32IPipelineCoordinator",
    "RV32IPipelineRetirementUnit",
    *(f"RV32ISingleCycle{stage}Stage" for stage in
      ("Fetch", "Decode", "Execute", "Memory", "Writeback", "NextPC")),
    "RV32IMemoryAlignmentUnit",
    "RV32IMemoryLanes", "RV32IMemoryAddress", "RV32IMemoryLanesDataOnly",
    "RV32IMemoryAddressDataOnly", "RV32ILoadExtender", "RV32IStatusPriority",
    "Incrementer<32,4>", "RV32IWritebackBypass",
    "RV32IExecutePacketStatus", "RV32IFetchStage", "RV32IMemoryStage", "RV32IDecodeControlUnit",
    # Gates and small parts: rows in name order hid how the signals run.
    "RV32IFetchRequest", "RV32IMemoryRequest", "RV32IRequestTagMatch", "RV32IBitPatternMatcher",
    "RV32IByteWriteMask", "RV32IBranchPredictor", "RV32IPredictionEntry", "RV32IPredictionTable",
    "RV32IPipelineExecutionStatus", *(f"Mux<2,{width}>" for width in (4, 8, 16, 32)),
}
ASPECTS = {
    "Decoder<5>": 2.1,
    "Mux<2,4>": .8, "Mux<2,32>": 2.1,
    "RV32IPredictionPath": .60, "RV32IBranchPredictor": .80,
    "RV32IPredictionTable": 1.6, "RV32IPredictionEntry": .8,
    "RV32IForwardedOperands": .75, "RV32IExecutePacketStatus": .75,
    "RV32IBaselinePipelineCore": .55,
    "RV32IBaselineFetchStage": .85, "RV32IBaselineDecodeStage": .9,
    "RV32IBaselineExecuteStage": .95, "RV32IBaselineMemoryStage": 1.0,
    "RV32IBaselineDependencyUnit": .65, "RV32IBaselineControl": .6,
    "RV32IBaselinePacketStatus": .65,
    "RV32IALUAddSub": .61,
    "ZeroDetect<32>": .38, "RV32IALUCompare": .84,
    "RV32ISingleCycleCore": .52, "RV32IFiveStageCore": .52,
    "RV32IFetchStage": .8, "RV32IDecodeStage": 1.0,
    "RV32IExecuteStage": .95, "RV32IMemoryStage": .95,
    "RV32IWritebackStage": 1.1, "RV32IPipelineExecutionStatus": .75,
    # Pipeline boundaries are narrow, stage-height banks, not small word boxes.
    "RV32IIFIDPipelineRegister": 2.6, "RV32IIDEXPipelineRegister": 2.6,
    "RV32IEXMEMPipelineRegister": 2.6, "RV32IMEMWBPipelineRegister": 2.6,
    "RV32IMemoryAlignmentUnit": .5, "RV32IDecodeControlUnit": .9,
    "RV32IBitPatternMatcher": .8, "RV32IForwardingUnit": .9,
    "RV32IHazardDetectionUnit": .7, "RV32IPipelineCoordinator": .38,
    "RV32IExecutionControlStatusUnit": .95, "RV32IPipelineRetirementUnit": .65,
    "RV32IMemoryLanes": .85,
    "RV32IMemoryLanesDataOnly": .80,
    "RV32IMemoryRequest": 1.5,
    "RV32IFetchRequest": 1.15,
    "Incrementer<32,4>": .72, "RV32IWritebackBypass": .65,
    "RV32IInstructionRecognition": 1.0, "RV32IDecodeControlSignals": 1.1,
    "RV32IDecodeControlField": .9, "RV32IMemoryAddress": .8,
    "RV32ILoadExtender": .8, "RV32ILoadByte": 1.0, "RV32IByteWriteMask": .8,
    "RV32IRequestTagMatch": 1.0, "RV32IStatusPriority": .65,
    "RV32ISingleCycleFetchStage": .9, "RV32ISingleCycleDecodeStage": .9,
    "RV32ISingleCycleExecuteStage": .9, "RV32ISingleCycleMemoryStage": 1.1,
    "RV32ISingleCycleWritebackStage": .7, "RV32ISingleCycleNextPCStage": .9,
}

# Width-aware parts use the same layout policy for every declared geometry.
for width in (8,16,32):
    for unit in ("ALU","AddSub","ArithmeticUnit","LogicUnit","BarrelShifter","CompareSelect",
                 "ALUResultSelector","ALUFlagUnit","ZeroDetect"):
        ALU_AUTOMATIC_TYPES.add(f"{unit}<{width}>")
for width in (4,8,16,32):
    kind=f"Mux<2,{width}>"
    BLOCK_TYPES.add(kind);ASPECTS[kind]=max(.8,2.1*width/32)
ASPECTS["Decoder<5,zero-disabled>"]=ASPECTS["Decoder<5>"]
BLOCK_TYPES.add("Decoder<5,zero-disabled>")
AUTOMATIC_TYPES.update(ALU_AUTOMATIC_TYPES)

def layout_kind(kind):
    # Config and packed-payload markers do not erase true width parameters.
    kind=kind.split("[",1)[0]
    if kind in ASPECTS or kind in AUTOMATIC_TYPES:return kind
    return kind.split("<",1)[0]


def revision(kind):
    if kind in {"RV32IFiveStageCore", "RV32IPipelineCoordinator", "RV32IBaselinePipelineCore"} or kind.endswith("PipelineRegister"):
        return ADVANCED_REVISION
    if kind == "RV32ISingleCycleCore":
        return SINGLE_CYCLE_REVISION
    if kind in ALU_AUTOMATIC_TYPES:
        return ALU_AUTOMATIC_REVISION
    if layout_kind(kind) in BLOCK_TYPES:
        return BLOCKS_REVISION
    return AUTOMATIC_REVISION if kind in AUTOMATIC_TYPES else REVISION


def defaults(kind):
    kind = layout_kind(kind)
    if kind not in ASPECTS:
        return {}
    aspect = ASPECTS[kind]
    title = (.06 if kind == "ZeroDetect<32>" else .045 if kind.endswith("Core") else .065 if kind == "RV32IPipelineCoordinator" else
             .24 if kind.endswith("PipelineRegister") else
             .14 if kind.endswith("Stage") or kind == "RV32IMemoryRequest" else .12)
    # Even the most pin-heavy stage fits its pins without stretching the box.
    # Coordinators have many outputs and intentionally occupy a wide rail.
    return {"aspect_ratio": aspect, "min_aspect_ratio": .08,
            "aspect_ratio_floor": .08, "title_bar_ratio": title,
            "pin_size_ratio": (.008 if kind == "RV32IPipelineCoordinator" else
                               .010 if kind in {"RV32IFiveStageCore", "RV32IBaselinePipelineCore"} else .018),
            "boundary_area_ratio": .025}


def natural(name):
    return [int(part) if part.isdigit() else part for part in re.split(r"(\d+)", name)]


class Floorplan:
    def __init__(self, aspects, aspect, title, vertical_fill=.86, child_stubs=None):
        self.aspects, self.aspect, self.result = aspects, aspect, {}
        self.top = max(.05, title/aspect+.025)
        self.vertical_fill = vertical_fill
        self.child_stubs = child_stubs or {}

    def slot(self, name, x, y, width, height):
        if name not in self.aspects:
            return
        # Floorplan rectangles use a common .05..1 body coordinate system.
        # Reserve the real title before fitting, including in wide control rails.
        scale = (1-self.top)/.95
        y, height = self.top+(y-.05)*scale, height*scale
        # Baseline slot spacing reserves 30%; larger pin footprints are bounded below.
        size = min(width / 1.30, height * self.aspect / self.aspects[name] * self.vertical_fill)
        if name in self.child_stubs:
            # A stub bounds half the pin height as well as horizontal reach.
            # Keep valid placements; shrink only footprints that exceed a slot.
            stub = self.child_stubs[name]
            size = min(size, width / (1 + 2 * stub),
                       height * self.aspect / (self.aspects[name] + 2 * stub))
        h = size * self.aspects[name] / self.aspect
        self.result[name] = {"rel_pos": [x + (width-size)/2, y + (height-h)/2],
                             "rel_width": size}

    def grid(self, names, rect, columns):
        names = [n for n in names if n in self.aspects and n not in self.result]
        if not names:
            return
        x, y, w, h = rect
        rows = math.ceil(len(names)/columns)
        for i, name in enumerate(names):
            self.slot(name, x+(i % columns)*w/columns, y+(i//columns)*h/rows,
                      w/columns, h/rows)

    def rest(self, rect, columns):
        self.grid(sorted(set(self.aspects)-set(self.result), key=natural), rect, columns)


def placements(kind, aspects, parent_aspect, child_stubs=None):
    kind = layout_kind(kind)
    if kind not in ASPECTS or not aspects or kind in AUTOMATIC_TYPES | {"RV32IFiveStageCore", "RV32ISingleCycleCore"}:
        # Stage internals and ALU components use normal connectivity layout.
        # Complete cores and request payloads have separate dedicated layouts.
        return None
    p = Floorplan(aspects, parent_aspect, defaults(kind)["title_bar_ratio"],
                  vertical_fill=.60 if kind == "RV32IDecodeControlField" else
                                .86,
                  child_stubs=child_stubs)
    names = list(aspects)
    if kind.endswith("PipelineRegister"):
        # Identical field ordering in all four pipeline latches. Compact
        # fields visibly pass through split -> narrow payload slices -> join;
        # full-width fields occupy the same middle storage column.
        fields = ("PC", "INSTRUCTION", "RS1_VALUE", "RS2_VALUE", "IMMEDIATE", "ALU_RESULT",
                  "STORE_DATA", "MEMORY_DATA", "PC_PLUS_4", "NEXT_PC", "CONTROL",
                  "REGISTER_ADDRESSES", "FETCH_STATUS", "EXECUTION_STATUS", "MEMORY_STATUS")
        p.grid(["NOT_FLUSH", "VALID_GATE", "VALID_STATE"], (.10,.06,.80,.12), 3)
        present = [f for f in fields if any(n.startswith(f+"_") for n in names)]
        for index, field in enumerate(present):
            row_y = .21 + index * .74 / len(present)
            row_height = .70 / len(present)
            p.slot(field+"_SPLIT",.05,row_y,.17,row_height)
            parts = sorted((n for n in names if n == field+"_STATE" or
                            n.startswith(field+"_STATE_")),key=natural)
            p.grid(parts,(.29,row_y,.42,row_height),max(1,len(parts)))
            p.slot(field+"_JOIN",.78,row_y,.17,row_height)
        if set(p.result) != set(names): return None
    elif kind in {"Decoder<5>","Decoder<5,zero-disabled>"}:
        # As the scenario's own drawing (tools/generate-decoder-layouts.py):
        # address bits and their inverses -> LOW (bits 0-1) -> HIGH (bits 2-4),
        # each beside the four matches it feeds -> one match per row, level
        # with its output pin -> the enable, one word gate between MATCH_WORD
        # and OUT_BITS.
        title = defaults(kind)["title_bar_ratio"] / parent_aspect

        def output(k):
            return title + (1 - title) * (k + 1) / 33

        def stand(name, x, centre, width):
            if name in aspects:
                height = width * aspects[name] / parent_aspect
                p.result[name] = {"rel_pos": [x, centre - height / 2], "rel_width": width}

        address, middle = output(10), (output(0) + output(31)) / 2
        stand("NOT_ADDR", .04, address + .05, .07)
        stand("ADDR_SPLIT", .15, address - .05, .07)
        stand("NOT_ADDR_BITS", .15, address + .05, .07)
        for i in range(4):
            stand(f"LOW_{i}", .265, output(8 * i + 3.5), .095)
        for i in range(8):
            stand(f"HIGH_PAIR_{i}", .395, output(4 * i + 1.5), .095)
            stand(f"HIGH_{i}", .525, output(4 * i + 1.5), .095)
        for i in range(32):
            stand(f"MATCH_{i}", .655, output(i), .095)
        stand("MATCH_WORD", .782, middle, .035)
        stand("ENABLE_WORD", .79, middle + .06, .042)
        stand("ENABLE", .848, middle, .065)
        stand("OUT_BITS", .934, middle, .035)
        stand("OUT0_ZERO", .90, output(0), .06)
        if set(p.result) != set(names): return None
    elif kind == "RV32IDecodeControlField":
        # Recognition lines enter from the left. Balanced OR levels advance
        # across the page, then optional default inversion and output packing.
        # Allocate only the levels that exist. A two-gate MEM_WRITE equation
        # must not inherit six mostly empty columns from the larger fields.
        p.slot("MATCH_BITS",.03,.09,.20,.84)
        levels = {}
        for name in names:
            match = re.search(r"_OR_(\d+)_\d+$", name)
            if match:
                levels.setdefault(int(match[1]), []).append(name)
        groups = [sorted(levels[level], key=natural) for level in sorted(levels)]
        tail = sorted((n for n in names if n.endswith(("_DEFAULT_NOT", "_CONSTANT"))), key=natural)
        if tail: groups.append(tail)
        step = .57 / max(1, len(groups))
        for column, group in enumerate(groups):
            p.grid(group, (.27 + column*step,.11,step*.90,.78), 1)
        p.slot("OUTPUT_BITS",.86,.12,.11,.76)
        if set(p.result) != set(names): return None
    elif kind == "RV32IBaselineDecodeStage":
        # Main decoder and register file stay readable at stage-focus scale.
        # Packing and terminal checks occupy smaller, separate slots.
        for name, rect in {
            "CONTROL": (.04,.09,.35,.43),
            "REGISTER_FILE": (.41,.45,.37,.43),
            "REGISTER_ADDRESSES": (.43,.13,.28,.20),
            "CONTROL_PACK": (.79,.09,.17,.43),
            "PACKET_STATUS": (.04,.63,.31,.26),
            "NO_EXECUTION_FAULT": (.10,.53,.19,.07),
            "PACKET_PASS": (.81,.61,.14,.29),
        }.items(): p.slot(name,*rect)
    elif kind == "RV32IBaselineExecuteStage":
        # Operand/control input at left; shared execution datapath in the
        # middle; next-PC/status selection at right; carried fields below.
        for name, rect in {
            "CONTROL_FIELDS": (.03,.10,.15,.47),
            "DATAPATH": (.22,.09,.39,.47),
            "NEXT_PC": (.65,.09,.30,.40),
            "PC_PLUS_4_ADD": (.24,.63,.23,.19),
            "FOUR": (.05,.76,.12,.08), "LOW": (.05,.87,.12,.05),
            "STORE_DATA": (.05,.62,.12,.08),
            "PACKET_STATUS": (.67,.65,.28,.26),
            "EXECUTION_STATUS_PACK": (.70,.51,.18,.10),
            "PACKET_PASS": (.22,.85,.37,.12),
        }.items(): p.slot(name,*rect)
    elif kind == "RV32IBaselineMemoryStage":
        # ACCESS is the datapath, not one more gate in the qualification
        # chain. Incoming checks stay left; outgoing fault gates stay right.
        for name, rect in {
            "CONTROL_FIELDS": (.04,.10,.14,.37),
            "PACKET_STATUS": (.04,.55,.26,.20),
            "ACCESS": (.33,.11,.45,.52),
            "MEMORY_STATUS_PACK": (.82,.12,.13,.22),
            "PACKET_PASS": (.36,.74,.60,.20),
        }.items(): p.slot(name,*rect)
        p.grid([n for n in names if n.startswith(("ACTIVE_", "TERMINAL_"))],
               (.82,.39,.14,.30), 1)
        p.rest((.035,.78,.28,.18), 3)
    elif kind == "RV32IDecodeStage":
        for name, rect in {
            "CONTROL": (.06,.09,.25,.36), "REGISTER_FILE": (.37,.09,.29,.36),
            "RS1_MUX": (.73,.10,.21,.15), "RS2_MUX": (.73,.29,.21,.15),
            "HAZARD": (.08,.51,.35,.24), "WB_BYPASS": (.54,.51,.37,.24),
        }.items(): p.slot(name,*rect)
        p.grid([n for n in names if "PACK" in n or n == "PASS"], (.06,.78,.88,.13), 7)
        p.rest((.06,.935,.88,.05), 10)
    elif kind == "RV32IExecuteStage":
        for name, rect in {
            "FORWARDED_OPERANDS": (.04,.09,.30,.35), "DATAPATH": (.39,.09,.32,.40),
            "NEXT_PC": (.76,.11,.20,.29), "PACKET_STATUS": (.62,.63,.33,.28),
            "PC_PLUS_4": (.30,.62,.23,.20), "FOUR": (.21,.64,.08,.08),
            "NO_CARRY": (.21,.82,.06,.05), "PACKET_PASS": (.28,.86,.26,.10),
            "CONTROL_FIELDS": (.04,.49,.30,.11), "REGISTER_FIELDS": (.40,.50,.26,.10),
            "EXECUTION_STATUS": (.78,.45,.17,.12),
        }.items(): p.slot(name,*rect)
        p.grid(["JUMP_DECISION", "CONTROL_TAKEN_0_0", "CONTROL_TAKEN_1_0"],
               (.04,.63,.15,.32), 1)
        if set(p.result) != set(names): return None
    elif kind == "RV32IForwardedOperands":
        p.slot("SELECT",.04,.10,.48,.70)
        p.grid(["OPERAND_A","OPERAND_B"],(.60,.10,.35,.72),1)
        p.slot("ZERO",.20,.86,.17,.08)
    elif kind == "RV32IPredictionPath":
        p.grid(["PREDECODE","PREDICTOR","IF_ID_PREDICTION","ID_EX_PREDICTION"],(.04,.09,.92,.37),4)
        p.slot("RECOVERY",.55,.57,.39,.35)
        p.slot("ACTUAL_NEXT_PC",.06,.55,.38,.17)
        p.slot("RECOVERY_PC_SELECT",.06,.77,.38,.17)
    elif kind == "RV32IWritebackStage":
        # All paths are combinational: unpack -> select / qualify -> outputs.
        p.grid(["CONTROL_UNPACK", "ADDRESSES_UNPACK", "FETCH_STATUS_UNPACK",
                "EXECUTION_STATUS_UNPACK", "MEMORY_STATUS_UNPACK"], (.04,.10,.23,.80), 1)
        p.slot("WRITEBACK_MUX", .38,.06,.53,.31)
        p.slot("RETIREMENT", .36,.41,.57,.39)
        p.slot("ZERO32", .30,.83,.13,.10)
        p.rest((.49,.84,.46,.10), 6)
    elif kind == "RV32IInstructionRecognition":
        # Shared predicates on the left; one instruction recognition row on
        # the right, then a single pair of bundled match outputs.
        p.grid([n for n in names if n.startswith("PREDECODE_")], (.04,.08,.38,.80), 2)
        instructions = {}
        for name in names:
            m = re.match(r"(RECOGNIZE_.*)_AND_\d+$", name)
            if m: instructions.setdefault(m[1], []).append(name)
        for i, group in enumerate(instructions.values()):
            p.grid(sorted(group,key=natural), (.49,.08+i*.80/len(instructions),.32,.80/len(instructions)),2)
        p.slot("MATCH_LINES",.86,.12,.11,.72)
    elif kind == "RV32IDecodeControlSignals":
        # Related outputs share a row: ALU, register use, writeback, memory,
        # control flow, and legality/terminal status.
        groups = (("ALU_OP","ALU_A_SEL","ALU_B_SEL"),
                  ("USES_RS1","USES_RS2","IMMEDIATE_SELECT"),
                  ("REG_WRITE","WRITEBACK_SEL","LEGAL"),
                  ("MEM_READ","MEM_WRITE","MEM_SIZE"),
                  ("BRANCH_TYPE","JUMP_TYPE","LOAD_SIGN_EXTEND"),
                  ("HALT_REQUEST","TRAP_REQUEST","DECODE_TRAP_CAUSE"))
        for row, group in enumerate(groups):
            p.grid(group,(.04,.08+row*.15,.92,.135),3)
    elif kind == "RV32ILoadByte":
        p.slot("DATA",.02,.12,.10,.74)
        p.slot("RESULT",.88,.12,.10,.74)
        p.grid(["BYTE_FILL","HALF_FILL"],(.20,.08,.61,.09),2)
        for bit in range(8):
            p.grid([f"BYTE_{bit}",f"HALF_{bit}",f"WORD_{bit}",f"RESULT_{bit}_0_0",f"RESULT_{bit}_1_0"],
                   (.15,.19+bit*.09,.70,.075),5)
    elif kind == "RV32IExecutionControlStatusUnit":
        # Preparation at left, explicit priority order down the middle, cause
        # selection at right, and architectural status storage along the bottom.
        priority = ["PC_MISALIGNED","IMEM_FAULT","DECODE_TRAP","HALT",
                    "DATA_MISALIGNED","DATA_FAULT","TARGET_MISALIGNED"]
        p.grid(["PRIORITY_"+n for n in priority],(.40,.08,.23,.71),1)
        p.grid([n for n in names if "MUX" in n],(.68,.23,.28,.53),2)
        p.grid([n for n in names if n.startswith("CAUSE_") and not n.endswith(("MUX","SPLIT","JOIN"))],
               (.68,.08,.28,.12),4)
        p.grid(["HALTED_STATE","TRAPPED_STATE"],(.10,.84,.33,.13),2)
        p.slot("TRAP_CAUSE_WORD",.55,.81,.35,.15)
        p.rest((.03,.08,.32,.72),5)
    else:
        return None
    if set(p.result) != set(aspects):
        return None
    return p.result

// The GPU's command processor (Part III stage 12; the stage 12 record): the
// host's registers, the block dispatcher and the copy engine.
//
// The host writes registers (REG_WE, REG_ADDR[5], REG_DATA[32]) and then the
// doorbell; while BUSY the command runs, and COMMANDS_DONE counts finished
// commands. Registers: 0-2 GRID_X/Y/Z, 3-5 BLOCK_X/Y/Z, 6 LOCAL_BYTES,
// 7 PARAM_COUNT (at most 8), 8-15 PARAM_0..7, 16 COPY_DIR (0 host to GPU,
// 1 GPU to host), 17 COPY_HOST, 18 COPY_GPU, 19 COPY_BYTES (a multiple of 4),
// 20 LOCAL_BASE (where local memory starts in GPU memory: 1,024 thread
// slots of LOCAL_BYTES per SM, SM 0 first), 31 DOORBELL (1 launch, 2 copy).
// LOCAL_BASE and LOCAL_BYTES are also outputs, for the crossbar's mapping.
//
// A launch empties the L2 slices (L2_RST; they are written through), then
// hands out the grid's blocks in order: an SM that is free or done is
// reset, its constant bank written (block and grid sizes, the local size,
// the parameters at c[0x0][0x160]), given the block number and launched.
// The launch is done when no block is left and every SM is done.
// A copy moves one word per two cycles: read the source port, then write
// the destination port (HMEM_* is host memory, GMEM_* the GPU's DRAM;
// each word shown with EN is answered on DATA_IN in the same cycle).
//
// Pins (S SMs s):
//   in:  CLK, RST, REG_WE, REG_ADDR[5], REG_DATA[32], SM_DONE_s, SM_ERROR_s,
//        HMEM_DATA_IN[32], GMEM_DATA_IN[32]
//   out: BUSY, COMMANDS_DONE[16], ERROR, L2_RST, SM_RST_s, SM_LAUNCH_s,
//        SM_CONST_WE_s, SM_CONST_ADDR_s[7], SM_CONST_DATA_s[32],
//        SM_CTAID_X_s / Y / Z[32], HMEM_EN, HMEM_WRITE, HMEM_ADDR[32],
//        HMEM_DATA[32], GMEM_EN, GMEM_WRITE, GMEM_ADDR[32], GMEM_DATA[32],
//        LOCAL_BASE[32], LOCAL_SIZE[32]
// Every output comes from a register.
#include "modules/gpu/GpuCommandProcessor.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
constexpr size_t REGS = 21;
enum Cmd : uint64_t { C_IDLE = 0, C_LAUNCH = 1, C_COPY = 2 };
enum Disp : uint64_t { D_IDLE = 0, D_RESET = 1, D_CONST = 2, D_GO = 3 };
}

void commandProcessorPins(IOComponent* p, size_t sms) {
    for (auto n : {"CLK", "RST", "REG_WE"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "REG_ADDR", PinType::INPUT, 5);
    wordPins(p, "REG_DATA", PinType::INPUT, 32);
    wordPins(p, "HMEM_DATA_IN", PinType::INPUT, 32);
    wordPins(p, "GMEM_DATA_IN", PinType::INPUT, 32);
    for (auto n : {"BUSY", "ERROR", "L2_RST", "HMEM_EN", "HMEM_WRITE", "GMEM_EN", "GMEM_WRITE"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "COMMANDS_DONE", PinType::OUTPUT, 16);
    for (auto n : {"HMEM_ADDR", "HMEM_DATA", "GMEM_ADDR", "GMEM_DATA", "LOCAL_BASE", "LOCAL_SIZE"}) wordPins(p, n, PinType::OUTPUT, 32);
    for (size_t s = 0; s < sms; ++s) {
        const std::string n = "_" + std::to_string(s);
        p->addPin("SM_DONE" + n, PinType::INPUT);
        p->addPin("SM_ERROR" + n, PinType::INPUT);
        for (auto o : {"SM_RST", "SM_LAUNCH", "SM_CONST_WE"}) p->addPin(o + n, PinType::OUTPUT);
        wordPins(p, "SM_CONST_ADDR" + n, PinType::OUTPUT, 7);
        wordPins(p, "SM_CONST_DATA" + n, PinType::OUTPUT, 32);
        for (auto o : {"SM_CTAID_X", "SM_CTAID_Y", "SM_CTAID_Z"}) wordPins(p, o + n, PinType::OUTPUT, 32);
    }
}

GpuCommandProcessor::GpuCommandProcessor(std::string name, size_t sms)
    : IOComponent(std::move(name), [sms](IOComponent* p) { commandProcessorPins(p, sms); }), sms_(sms),
      type_("GpuCommandProcessor<" + std::to_string(sms) + ">") {}

void GpuCommandProcessor::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t NS = sms_, sb = std::max<size_t>(1, log2Exact(NS));
    auto num = [](size_t k) { return std::to_string(k); };
    auto in1 = [&](const std::string& n) { return readWord(l, *this, n, 1)[0]; };
    const P clk = in1("CLK"), rst = in1("RST"), regWe = in1("REG_WE");
    const auto regAddr = readWord(l, *this, "REG_ADDR", 5), regData = readWord(l, *this, "REG_DATA", 32);
    const auto hmemIn = readWord(l, *this, "HMEM_DATA_IN", 32), gmemIn = readWord(l, *this, "GMEM_DATA_IN", 32);
    V smDone, smError;
    for (size_t s = 0; s < NS; ++s) {
        smDone.push_back(in1("SM_DONE_" + num(s)));
        smError.push_back(in1("SM_ERROR_" + num(s)));
    }

    // ---- the host's registers ----
    const auto we = step(b, l, "REGISTER_WRITE", "GpuCpRegisterWrite", {{"WE", {regWe}}, {"ADDR", regAddr}}, {{"WE", REGS}, {"DOORBELL", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            V w;
            for (size_t r = 0; r < REGS; ++r) w.push_back(g.land({in.at("WE")[0], matches(g, in.at("ADDR"), r)}));
            return {{"WE", w}, {"DOORBELL", {g.land({in.at("WE")[0], matches(g, in.at("ADDR"), 31)})}}};
        });
    std::vector<StateReg> reg;
    for (size_t r = 0; r < REGS; ++r) {
        reg.push_back(heldReg(b, l, "REG_" + num(r), 32, clk, rst));
        setEnable(l, reg.back(), we.at("WE")[r]);
        setD(l, reg.back(), regData);
    }
    auto R = [&](size_t r) { return reg[r].q; };

    // ---- state ----
    auto cmd = stateReg(l, "COMMAND", 2, clk, rst);
    auto done = stateReg(l, "COMMANDS_DONE", 16, clk, rst);
    auto disp = stateReg(l, "DISPATCH", 2, clk, rst);
    auto target = stateReg(l, "TARGET", sb, clk, rst);  // the SM being set up
    auto item = stateReg(l, "ITEM", 4, clk, rst);       // the constant word being written
    auto bx = heldReg(b, l, "BLOCK_X", 32, clk, rst), by = heldReg(b, l, "BLOCK_Y", 32, clk, rst), bz = heldReg(b, l, "BLOCK_Z", 32, clk, rst);
    auto left = stateReg(l, "BLOCKS_LEFT", 1, clk, rst);
    auto l2Rst = stateReg(l, "L2_RST", 1, clk, rst);
    auto error = stateReg(l, "ERROR", 1, clk, rst);
    std::vector<StateReg> running, smRst, smLaunch, constWe, constAddr, constData, ctaX, ctaY, ctaZ;
    for (size_t s = 0; s < NS; ++s) {
        const std::string n = "_" + num(s);
        running.push_back(stateReg(l, "RUNNING" + n, 1, clk, rst));
        smRst.push_back(stateReg(l, "SM_RST" + n, 1, clk, rst));
        smLaunch.push_back(stateReg(l, "SM_LAUNCH" + n, 1, clk, rst));
        constWe.push_back(stateReg(l, "CONST_WE" + n, 1, clk, rst));
        constAddr.push_back(stateReg(l, "CONST_ADDR" + n, 7, clk, rst));
        constData.push_back(heldReg(b, l, "CONST_DATA" + n, 32, clk, rst));
        ctaX.push_back(heldReg(b, l, "CTAID_X" + n, 32, clk, rst));
        ctaY.push_back(heldReg(b, l, "CTAID_Y" + n, 32, clk, rst));
        ctaZ.push_back(heldReg(b, l, "CTAID_Z" + n, 32, clk, rst));
    }
    // The copy engine: words left, the next addresses, phase (0 read, 1 write), the word moving.
    auto cwords = stateReg(l, "COPY_LEFT", 16, clk, rst);
    auto chost = heldReg(b, l, "COPY_HOST_AT", 32, clk, rst), cgpu = heldReg(b, l, "COPY_GPU_AT", 32, clk, rst);
    auto cphase = stateReg(l, "COPY_PHASE", 2, clk, rst); // 0 show the read, 1 take the word and show the write, 2 the write shown
    auto cword = heldReg(b, l, "COPY_WORD", 32, clk, rst);
    auto hEn = stateReg(l, "HMEM_EN", 1, clk, rst), hWrite = stateReg(l, "HMEM_WRITE", 1, clk, rst);
    auto gEn = stateReg(l, "GMEM_EN", 1, clk, rst), gWrite = stateReg(l, "GMEM_WRITE", 1, clk, rst);
    auto hAddr = heldReg(b, l, "HMEM_ADDR", 32, clk, rst), hData = heldReg(b, l, "HMEM_DATA", 32, clk, rst);
    auto gAddr = heldReg(b, l, "GMEM_ADDR", 32, clk, rst), gData = heldReg(b, l, "GMEM_DATA", 32, clk, rst);

    // ---- CONTROL ----
    V runBits, doneBits;
    for (size_t s = 0; s < NS; ++s) runBits.push_back(running[s].q[0]);
    Signals cin{{"CMD", cmd.q}, {"DOORBELL", {we.at("DOORBELL")[0]}}, {"BELL_DATA", slice(regData, 0, 2)}, {"DONE_COUNT", done.q},
                {"DISP", disp.q}, {"TARGET", target.q}, {"ITEM", item.q}, {"BX", bx.q}, {"BY", by.q}, {"BZ", bz.q}, {"LEFT", left.q},
                {"RUNNING", runBits}, {"SM_DONE", smDone}, {"SM_ERROR", smError}, {"ERROR", error.q}, {"COPY_LEFT", cwords.q},
                {"COPY_PHASE", cphase.q}, {"COPY_HOST_AT", chost.q}, {"COPY_GPU_AT", cgpu.q}, {"COPY_WORD", cword.q}, {"HMEM_IN", hmemIn},
                {"GMEM_IN", gmemIn}};
    for (size_t r = 0; r < REGS; ++r) cin.push_back({"R" + num(r), R(r)});
    Widths cout{{"CMD_NEXT", 2}, {"DONE_NEXT", 16}, {"DISP_NEXT", 2}, {"TARGET_NEXT", sb}, {"ITEM_NEXT", 4}, {"B_LOAD", 1}, {"BX_D", 32},
                {"BY_D", 32}, {"BZ_D", 32}, {"LEFT_NEXT", 1}, {"L2_RST_NEXT", 1}, {"ERROR_NEXT", 1}, {"RUNNING_NEXT", NS}, {"SM_RST_NEXT", NS},
                {"SM_LAUNCH_NEXT", NS}, {"CONST_WE_NEXT", NS}, {"CONST_ADDR_D", 7}, {"CONST_DATA_D", 32}, {"CONST_LOAD", NS},
                {"CTA_LOAD", NS}, {"COPY_LEFT_NEXT", 16}, {"COPY_PHASE_NEXT", 2}, {"COPY_AT_LOAD", 1}, {"COPY_HOST_D", 32},
                {"COPY_GPU_D", 32}, {"COPY_WORD_LOAD", 1}, {"COPY_WORD_D", 32}, {"MEM_LOAD", 1}, {"H_EN", 1}, {"H_WRITE", 1}, {"H_ADDR", 32},
                {"H_DATA", 32}, {"G_EN", 1}, {"G_WRITE", 1}, {"G_ADDR", 32}, {"G_DATA", 32}};
    const auto ctl = step(b, l, "CONTROL", "GpuCpControl", cin, cout,
        [NS, sb](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* n) { return in.at(n)[0]; };
            auto Rg = [&](size_t r) { return in.at("R" + std::to_string(r)); };
            const auto& cmd = in.at("CMD");
            const P idle = matches(g, cmd, C_IDLE), launching = matches(g, cmd, C_LAUNCH), copying = matches(g, cmd, C_COPY);
            const auto& bell = in.at("BELL_DATA");
            const P startLaunch = g.land({g.land({idle, f("DOORBELL")}), matches(g, bell, 1)});
            const P startCopy = g.land({g.land({idle, f("DOORBELL")}), matches(g, bell, 2)});
            const auto& dp = in.at("DISP");
            const P dIdle = matches(g, dp, D_IDLE), dReset = matches(g, dp, D_RESET), dConst = matches(g, dp, D_CONST), dGo = matches(g, dp, D_GO);
            const auto& running = in.at("RUNNING");
            const auto& smDone = in.at("SM_DONE");
            // An SM is free when it runs no block, or its block is done.
            V freeSm;
            for (size_t s = 0; s < NS; ++s) freeSm.push_back(g.lor({g.inv(running[s]), smDone[s]}));
            V pick = constantBits(g, 0, sb);
            for (size_t s = NS; s-- > 0;) {
                const auto k = constantBits(g, s, sb);
                pick = choose(g, freeSm[s], pick, k);
            }
            const P anyFree = anyOf(g, freeSm);
            const P left = f("LEFT");
            const P setup = g.land({g.land({launching, dIdle}), g.land({left, anyFree})});
            // The constant words: block sizes, grid sizes, the local size, then the parameters.
            const auto& it = in.at("ITEM");
            const auto nparams = slice(Rg(7), 0, 4);
            const auto items = add(g, nparams, constantBits(g, 7, 4)); // 7 + parameters
            const auto itemUp = increment(g, it);
            const P lastItem = same(g, itemUp, items);
            std::vector<V> datas;
            for (size_t r : {3, 4, 5, 0, 1, 2, 6}) datas.push_back(Rg(r));
            for (size_t r = 8; r < 16; ++r) datas.push_back(Rg(r));
            const auto constData = select(g, datas, it);
            const auto lowAddr = widen(g, it, 7);                                        // items 0-5: words 0-5
            const auto ten = constantBits(g, 10, 7);                                     // item 6: c[0x0][0x28]
            const auto paramAddr = add(g, widen(g, it, 7), constantBits(g, 88 - 7, 7)); // items 7+: c[0x0][0x160 + 4i]
            const P isLocal = matches(g, it, 6);
            const P isParam = g.land({it[3], g.lor({it[0], g.lor({it[1], it[2]})})});    // item >= 7: 7, 9.., not 8? handled below
            (void)isParam;
            const auto seven = constantBits(g, 7, 4);
            const P atLeast7 = subtractWide(g, it, seven).second;
            V constAddr = choose(g, atLeast7, lowAddr, paramAddr);
            constAddr = choose(g, isLocal, constAddr, ten);
            // Dispatcher steps.
            V dpNext = dp;
            auto setD = [&](P when, uint64_t v) {
                const auto value = constantBits(g, v, 2);
                dpNext = choose(g, when, dpNext, value);
            };
            setD(setup, D_RESET);
            setD(dReset, D_CONST);
            setD(g.land({dConst, lastItem}), D_GO);
            setD(dGo, D_IDLE);
            const auto target = choose(g, setup, in.at("TARGET"), pick);
            V itemNext = choose(g, dConst, it, itemUp);
            const auto zero4 = constantBits(g, 0, 4);
            itemNext = choose(g, setup, itemNext, zero4);
            // The block number after this one (x fastest), and whether one is left.
            const auto& bxv = in.at("BX");
            const auto& byv = in.at("BY");
            const auto& bzv = in.at("BZ");
            const auto x1 = increment(g, bxv), y1 = increment(g, byv), z1 = increment(g, bzv);
            const P xWrap = same(g, x1, Rg(0)), yWrap = same(g, y1, Rg(1)), zWrap = same(g, z1, Rg(2));
            const auto zero32 = constantBits(g, 0, 32);
            const auto nx = choose(g, xWrap, x1, zero32);
            const auto yAfter = choose(g, yWrap, y1, zero32);
            const auto ny = choose(g, xWrap, byv, yAfter);
            const P xyWrap = g.land({xWrap, yWrap});
            const auto nz = choose(g, xyWrap, bzv, z1);
            const P lastBlock = g.land({xyWrap, zWrap});
            V bxD = choose(g, startLaunch, nx, zero32), byD = choose(g, startLaunch, ny, zero32), bzD = choose(g, startLaunch, nz, zero32);
            const P bLoad = g.lor({startLaunch, dGo});
            V leftNext = choose(g, dGo, V{left}, V{g.inv(lastBlock)});
            leftNext = choose(g, startLaunch, leftNext, V{g.bit(true)});
            // Per SM: reset, constants, block number, launch, running.
            V runNext, rstNext, launchNext, cweNext, cload, ctaLoad;
            for (size_t s = 0; s < NS; ++s) {
                const P mine = matches(g, in.at("TARGET"), s);
                const P mineAtSetup = g.land({setup, matches(g, pick, s)});
                const P go = g.land({dGo, mine});
                // Running until done; a new block takes it again at GO.
                const P stillRuns = g.land({running[s], g.inv(smDone[s])});
                V r = V{g.lor({stillRuns, go})};
                r = choose(g, startLaunch, r, V{g.bit(false)});
                runNext.push_back(r[0]);
                rstNext.push_back(mineAtSetup);
                launchNext.push_back(go);
                cweNext.push_back(g.land({dConst, mine}));
                cload.push_back(g.land({dConst, mine}));
                ctaLoad.push_back(g.land({dConst, g.land({mine, matches(g, it, 0)})}));
            }
            // The launch is done when no block is left, nothing is being set up and every SM is free.
            const P allFree = allOf(g, freeSm);
            const P launchDone = g.land({g.land({launching, g.inv(left)}), g.land({dIdle, allFree})});
            // The copy engine: per word, show the read; take its word and show the write; then the next word.
            const auto& cl = in.at("COPY_LEFT");
            const auto& cp = in.at("COPY_PHASE");
            const P copyAny = anyOf(g, cl);
            const P toGpu = g.inv(Rg(16)[0]);
            const P p0 = matches(g, cp, 0), p1 = matches(g, cp, 1), p2 = matches(g, cp, 2);
            const P reading = g.land({g.land({copying, copyAny}), p0}); // load the read access
            const P taking = g.land({copying, p1});                     // the read is shown: keep its word, load the write
            const P written = g.land({copying, p2});                    // the write is shown
            const P copyDone = g.land({copying, g.land({g.inv(copyAny), p0})});
            const auto wordsOf = slice(Rg(19), 2, 16);
            const auto clDown = decrementOrZero(g, cl);
            V clNext = choose(g, written, cl, clDown);
            clNext = choose(g, startCopy, clNext, wordsOf);
            V cpNext = cp;
            const auto one2 = constantBits(g, 1, 2), two2 = constantBits(g, 2, 2), zero2 = constantBits(g, 0, 2);
            cpNext = choose(g, reading, cpNext, one2);
            cpNext = choose(g, taking, cpNext, two2);
            cpNext = choose(g, written, cpNext, zero2);
            const auto four = constantBits(g, 4, 32);
            const auto hostUp = add(g, in.at("COPY_HOST_AT"), four);
            const auto gpuUp = add(g, in.at("COPY_GPU_AT"), four);
            const auto hostD = choose(g, startCopy, hostUp, Rg(17));
            const auto gpuD = choose(g, startCopy, gpuUp, Rg(18));
            const P atLoad = g.lor({startCopy, written});
            // The ports' registers: the read in phase 0, the write (with the word just read) in phase 1, quiet after.
            const auto readWord = choose(g, toGpu, in.at("GMEM_IN"), in.at("HMEM_IN"));
            const P hEn = g.lor({g.land({reading, toGpu}), g.land({taking, g.inv(toGpu)})});
            const P gEn = g.lor({g.land({reading, g.inv(toGpu)}), g.land({taking, toGpu})});
            const P hW = g.land({taking, g.inv(toGpu)}), gW = g.land({taking, toGpu});
            const P writing = taking;
            // Commands.
            V cmdNext = cmd;
            auto setC = [&](P when, uint64_t v) {
                const auto value = constantBits(g, v, 2);
                cmdNext = choose(g, when, cmdNext, value);
            };
            setC(startLaunch, C_LAUNCH);
            setC(startCopy, C_COPY);
            setC(g.lor({launchDone, copyDone}), C_IDLE);
            const auto doneUp = increment(g, in.at("DONE_COUNT"));
            const auto doneNext = choose(g, g.lor({launchDone, copyDone}), in.at("DONE_COUNT"), doneUp);
            const P errNext = g.lor({f("ERROR"), anyOf(g, in.at("SM_ERROR"))});
            return {{"CMD_NEXT", cmdNext}, {"DONE_NEXT", doneNext}, {"DISP_NEXT", dpNext}, {"TARGET_NEXT", target}, {"ITEM_NEXT", itemNext},
                    {"B_LOAD", {bLoad}}, {"BX_D", bxD}, {"BY_D", byD}, {"BZ_D", bzD}, {"LEFT_NEXT", leftNext}, {"L2_RST_NEXT", {startLaunch}},
                    {"ERROR_NEXT", {errNext}}, {"RUNNING_NEXT", runNext}, {"SM_RST_NEXT", rstNext}, {"SM_LAUNCH_NEXT", launchNext},
                    {"CONST_WE_NEXT", cweNext}, {"CONST_ADDR_D", constAddr}, {"CONST_DATA_D", constData}, {"CONST_LOAD", cload},
                    {"CTA_LOAD", ctaLoad}, {"COPY_LEFT_NEXT", clNext}, {"COPY_PHASE_NEXT", cpNext}, {"COPY_AT_LOAD", {atLoad}},
                    {"COPY_HOST_D", hostD}, {"COPY_GPU_D", gpuD}, {"COPY_WORD_LOAD", {taking}}, {"COPY_WORD_D", readWord},
                    {"MEM_LOAD", {anyOf(g, {reading, writing, written})}}, {"H_EN", {hEn}}, {"H_WRITE", {hW}}, {"H_ADDR", in.at("COPY_HOST_AT")},
                    {"H_DATA", readWord}, {"G_EN", {gEn}}, {"G_WRITE", {gW}}, {"G_ADDR", in.at("COPY_GPU_AT")}, {"G_DATA", readWord}};
        });
    auto C = [&](const char* n) { return ctl.at(n); };
    setD(l, cmd, C("CMD_NEXT"));
    setD(l, done, C("DONE_NEXT"));
    setD(l, disp, C("DISP_NEXT"));
    setD(l, target, C("TARGET_NEXT"));
    setD(l, item, C("ITEM_NEXT"));
    for (auto [r, n] : std::initializer_list<std::pair<const StateReg*, const char*>>{{&bx, "BX_D"}, {&by, "BY_D"}, {&bz, "BZ_D"}}) {
        setEnable(l, *r, C("B_LOAD")[0]);
        setD(l, *r, C(n));
    }
    setD(l, left, C("LEFT_NEXT"));
    setD(l, l2Rst, C("L2_RST_NEXT"));
    setD(l, error, C("ERROR_NEXT"));
    for (size_t s = 0; s < NS; ++s) {
        setD(l, running[s], {C("RUNNING_NEXT")[s]});
        setD(l, smRst[s], {C("SM_RST_NEXT")[s]});
        setD(l, smLaunch[s], {C("SM_LAUNCH_NEXT")[s]});
        setD(l, constWe[s], {C("CONST_WE_NEXT")[s]});
        setD(l, constAddr[s], C("CONST_ADDR_D"));
        setEnable(l, constData[s], C("CONST_LOAD")[s]);
        setD(l, constData[s], C("CONST_DATA_D"));
        for (auto* r : {&ctaX[s], &ctaY[s], &ctaZ[s]}) setEnable(l, *r, C("CTA_LOAD")[s]);
        setD(l, ctaX[s], bx.q);
        setD(l, ctaY[s], by.q);
        setD(l, ctaZ[s], bz.q);
    }
    setD(l, cwords, C("COPY_LEFT_NEXT"));
    setD(l, cphase, C("COPY_PHASE_NEXT"));
    setEnable(l, chost, C("COPY_AT_LOAD")[0]);
    setD(l, chost, C("COPY_HOST_D"));
    setEnable(l, cgpu, C("COPY_AT_LOAD")[0]);
    setD(l, cgpu, C("COPY_GPU_D"));
    setEnable(l, cword, C("COPY_WORD_LOAD")[0]);
    setD(l, cword, C("COPY_WORD_D"));
    setD(l, hEn, C("H_EN"));
    setD(l, hWrite, C("H_WRITE"));
    setD(l, gEn, C("G_EN"));
    setD(l, gWrite, C("G_WRITE"));
    for (auto* r : {&hAddr, &hData, &gAddr, &gData}) setEnable(l, *r, C("MEM_LOAD")[0]);
    setD(l, hAddr, C("H_ADDR"));
    setD(l, hData, C("H_DATA"));
    setD(l, gAddr, C("G_ADDR"));
    setD(l, gData, C("G_DATA"));

    // ---- outputs: registers only ----
    const P busy = l.lor({cmd.q[0], cmd.q[1]});
    driveWord(l, {busy}, *this, "BUSY");
    driveWord(l, done.q, *this, "COMMANDS_DONE");
    driveWord(l, error.q, *this, "ERROR");
    driveWord(l, l2Rst.q, *this, "L2_RST");
    driveWord(l, reg[20].q, *this, "LOCAL_BASE");
    driveWord(l, reg[6].q, *this, "LOCAL_SIZE");
    driveWord(l, hEn.q, *this, "HMEM_EN");
    driveWord(l, hWrite.q, *this, "HMEM_WRITE");
    driveWord(l, hAddr.q, *this, "HMEM_ADDR");
    driveWord(l, hData.q, *this, "HMEM_DATA");
    driveWord(l, gEn.q, *this, "GMEM_EN");
    driveWord(l, gWrite.q, *this, "GMEM_WRITE");
    driveWord(l, gAddr.q, *this, "GMEM_ADDR");
    driveWord(l, gData.q, *this, "GMEM_DATA");
    for (size_t s = 0; s < NS; ++s) {
        const std::string n = "_" + num(s);
        driveWord(l, smRst[s].q, *this, "SM_RST" + n);
        driveWord(l, smLaunch[s].q, *this, "SM_LAUNCH" + n);
        driveWord(l, constWe[s].q, *this, "SM_CONST_WE" + n);
        driveWord(l, constAddr[s].q, *this, "SM_CONST_ADDR" + n);
        driveWord(l, constData[s].q, *this, "SM_CONST_DATA" + n);
        driveWord(l, ctaX[s].q, *this, "SM_CTAID_X" + n);
        driveWord(l, ctaY[s].q, *this, "SM_CTAID_Y" + n);
        driveWord(l, ctaZ[s].q, *this, "SM_CTAID_Z" + n);
    }
    (void)doneBits;
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t S> const ComponentFamily& commandProcessorFamily() {
    static const std::string id = "gpu.command-processor.s" + std::to_string(S);
    static const std::string type = "GpuCommandProcessor<" + std::to_string(S) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::commandProcessorPins(p, S); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuCommandProcessor>(c, n, S); },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuCommandProcessor(size_t sms) {
    if (sms == 1) return commandProcessorFamily<1>();
    if (sms == 2) return commandProcessorFamily<2>();
    if (sms == 4) return commandProcessorFamily<4>();
    throw std::invalid_argument("GpuCommandProcessor: the instances have 1, 2 or 4 SMs");
}
} // namespace circuit::families

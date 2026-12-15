// Entry points of one AX build (namespace AxDspHle, renamed AxDspHleRef for the reference).
#undef private
namespace AxDspHle {

void TestBegin(bool worker, int pbLayout, int commandLayout, uint32_t crc) {
    RuntimeConfigFile::g_mixWorker = worker;
    Init();
    AXWii& ax = Instance();
    ax.m_pbLayout = static_cast<PBLayout>(pbLayout);
    ax.m_commandLayout = static_cast<AXCommandLayout>(commandLayout);
    ax.m_ucodeCrc = crc;
    while (ax.CheckMailFromDSP()) {
        ax.ReadMailFromDSP();
    }
}

// One AX frame: the two mails that hand the command list over, then the join Audio_HLE_Tick does before
// anything reads the result. Returns a hash of the mails the DSP sent back.
// An access violation on the guest thread (a PB chain or update list into unmapped memory, which the
// runtime would crash on) sets *violation; both builds must raise it at the same point.
uint64_t TestFrame(uint32_t cmdAddr, uint32_t words, bool onWorkerThread, bool* violation) {
    *violation = false;
    t_onMixWorker = onWorkerThread;
    try {
        SendMailToDSP(kMailCmdList | words);
        SendMailToDSP(cmdAddr);
        JoinMixWorker();
    } catch (const Memory::AccessViolation&) {
        t_onMixWorker = false;
        *violation = true;
        return 0;
    }
    t_onMixWorker = false;
    uint64_t hash = 0;
    while (CheckMailFromDSP()) {
        hash = hash * 1000003u + ReadMailFromDSP();
    }
    ServiceDeferredCallbacks();
    return hash;
}

int TestPbLayout() { return static_cast<int>(Instance().m_pbLayout); }

const uint8_t* TestSpeaker(uint32_t addr, uint32_t bytes) { return SpeakerBlock(addr, bytes); }

void TestEnd() { ShutdownMixWorker(); }

} // namespace AxDspHle

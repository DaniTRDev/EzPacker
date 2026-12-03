#include "EzProtectorTestSuite.h"
#include "Pipeline/ProtectionPassRegistry.h"
#include "Pipeline/ProtectionPipeline.h"

using namespace EzProtector;

namespace
{

class DummyPass final : public IProtectionPass
{
  public:
    DummyPass(std::string id, ProtectionPhase phase, std::vector<std::string_view> deps = {})
        : m_id(std::move(id)), m_phase(phase), m_deps(std::move(deps))
    {
    }

    std::string_view getId() const noexcept override { return m_id; }
    std::string_view getName() const noexcept override { return m_id; }
    ProtectionPhase getPhase() const noexcept override { return m_phase; }
    std::vector<std::string_view> getDependencies() const override { return m_deps; }
    bool isEnabled(const ProtectionPolicy &) const noexcept override { return true; }

  private:
    std::string m_id;
    ProtectionPhase m_phase;
    std::vector<std::string_view> m_deps;
};

} // namespace

TEST_F(EzProtectorTestSuite, BuiltinRegistrySchedulesTopologicalOrder)
{
    ProtectionPassRegistry registry;
    registry.registerBuiltinPasses();

    ProtectionPipeline pipeline;
    for (auto &pass : registry.createAllPasses())
    {
        pipeline.addPass(std::move(pass));
    }

    std::string err;
    ASSERT_TRUE(pipeline.buildSchedule(err)) << err;
    const auto &sched = pipeline.getScheduledPasses();
    ASSERT_EQ(sched.size(), 13U);
    EXPECT_EQ(sched[0]->getId(), "mir.hot_loop_analyzer");
    EXPECT_EQ(sched[1]->getId(), "mir.obfuscation.planner");
    EXPECT_EQ(sched[2]->getId(), "mir.string_encrypt");
    EXPECT_EQ(sched[3]->getId(), "mir.const_encrypt");
    EXPECT_EQ(sched[4]->getId(), "mir.mba");
    EXPECT_EQ(sched[5]->getId(), "mir.opaque");
    EXPECT_EQ(sched[6]->getId(), "mir.svp");
    EXPECT_EQ(sched[7]->getId(), "mir.cff");
    EXPECT_EQ(sched[8]->getId(), "mir.inst_mutate");
    EXPECT_EQ(sched[9]->getId(), "virtualizer.planner");
    EXPECT_EQ(sched[10]->getId(), "section.anti_disasm");
    EXPECT_EQ(sched[11]->getId(), "integrity.manifest");
    EXPECT_EQ(sched[12]->getId(), "section.encrypt");
}

TEST_F(EzProtectorTestSuite, DetectsMissingDependencyAndCycles)
{
    ProtectionPipeline missingDep;
    missingDep.addPass(std::make_unique<DummyPass>("a", ProtectionPhase::PostSsaMir, std::vector<std::string_view>{ "missing" }));
    std::string err;
    EXPECT_FALSE(missingDep.buildSchedule(err));
    EXPECT_NE(err.find("missing"), std::string::npos);

    ProtectionPipeline cyclic;
    cyclic.addPass(std::make_unique<DummyPass>("a", ProtectionPhase::PostSsaMir, std::vector<std::string_view>{ "b" }));
    cyclic.addPass(std::make_unique<DummyPass>("b", ProtectionPhase::PostSsaMir, std::vector<std::string_view>{ "a" }));
    EXPECT_FALSE(cyclic.buildSchedule(err));
    EXPECT_NE(err.find("Cycle"), std::string::npos);
}

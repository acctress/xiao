#include <catch2/catch_test_case_info.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>
#include <catch2/reporters/catch_reporter_streaming_base.hpp>

#include <format>
#include <string>

namespace
{
    class SamplesReporter final : public Catch::StreamingReporterBase
    {
    public:
        using StreamingReporterBase::StreamingReporterBase;

        static std::string getDescription( )
        { return "One JSON line per benchmark with every sample in nanoseconds"; }

        void benchmarkEnded( const Catch::BenchmarkStats<>& stats ) override
        {
            m_stream << std::format( R"({{"case":"{}","name":"{}","samples":[)", currentTestCaseInfo->name, stats.info.name );
            for ( auto sep = ""; const auto& s : stats.samples )
            {
                m_stream << sep << std::format( "{:.1f}", s.count( ) );
                sep = ",";
            }
            m_stream << "]}\n";
        }
    };
}

CATCH_REGISTER_REPORTER( "samples", SamplesReporter )

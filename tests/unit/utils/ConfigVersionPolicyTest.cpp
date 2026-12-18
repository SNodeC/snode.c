#include "log/SemanticLogger.h"
#include "support/TestResult.h"
#include "utils/Config.h"

#include <string>
#include <string_view>

int main(int argc, char* argv[]) {
    tests::support::TestResult result;
    const bool showVersion = argc > 1 && std::string_view(argv[1]) == "--version=true";
    const auto expectedFormat = showVersion ? logger::LogManager::Format::Text : logger::LogManager::Format::Json;

    const bool initialized = utils::Config::init(argc, argv);
    result.expectTrue(initialized, "initial parse succeeds");
    if (initialized) {
        result.expectTrue(logger::LogManager::format() == expectedFormat, "initial parse applies --log-format only for startup");
        result.expectTrue(!logger::LogManager::isFrozen(), "initial parse leaves the policy mutable");
        result.expectTrue(utils::Config::bootstrap() == !showVersion, "bootstrap starts only when the version flag is false");
        result.expectTrue(logger::LogManager::format() == expectedFormat, "bootstrap uses the same logging policy as the initial parse");
        result.expectTrue(logger::LogManager::isFrozen() == !showVersion, "only application startup freezes the logging policy");
        utils::Config::terminate();
    }

    return result.processResult();
}

#include "ProviderFixtures.h"

namespace qg::test {

void providerParserTests() {
    auto c = provider::parseUsage(ProviderKind::Codex, Json::parse(R"({
        "rate_limit":{"primary_window":{"used_percent":0,"limit_window_seconds":18000,"reset_at":2000000000},
                      "secondary_window":{"used_percent":100,"limit_window_seconds":604800}},
        "rate_limit_reset_credits":{"available_count":2}})"));
    check(c.windows.size() == 2 && c.windows[0].resetEpoch == 2000000000 && c.windows[0].name == "5h" &&
              c.windows[1].name == "Week" && c.windows[0].usedPercent == 0 && c.windows[1].usedPercent == 100 &&
              c.savedResets == 2,
          "Codex quota windows and credits");
    // Synthetic JWT payloads share the email and opening chatgpt_plan_type claim.
    // Each suffix encodes its plan value and the closing JSON delimiters.
    const std::string prefix = "x.eyJlbWFpbCI6InF1b3RhQGV4YW1wbGUuY29tIiwiaHR0cHM6Ly9hcGkub3BlbmFp"
                               "LmNvbS9hdXRoIjp7ImNoYXRncHRfcGxhbl90eXBlIjoi";
    for (const auto& [suffix, label] : {std::pair{"cHJvIn19", "Pro"},
                                        {"cHJvbGl0ZSJ9fQ", "Pro Lite"},
                                        {"cGx1cyJ9fQ", "Plus"},
                                        {"ZnJlZSJ9fQ", "Free"},
                                        {"dGVhbSJ9fQ", "Team"},
                                        {"YnVzaW5lc3MifX0", "Business"},
                                        {"ZW50ZXJwcmlzZSJ9fQ", "Enterprise"},
                                        {"dW5yZWNvZ25pemVkIn19", ""}}) {
        Json auth = Json::object(), tokens = Json::object();
        tokens.set("id_token", Json::str(prefix + suffix + ".y"));
        auth.set("tokens", std::move(tokens));
        provider::readCodexIdentity(auth, c);
        check(c.email == "quota@example.com" && c.tier == label, "Codex JWT identity and tier");
    }
    const auto bad = provider::parseUsage(
        ProviderKind::Codex, Json::parse(R"({"rate_limit":{"primary_window":{"used_percent":101}}})"));
    check(bad.windows.empty() && !bad.error.empty(), "invalid utilization");
    auto ag = provider::parseUsage(ProviderKind::Antigravity,
                                   Json::parse(R"({"status":"SUCCESS","command":{"name":"usage","data":{"groups":[
        {"name":"Gemini Models","buckets":[{"window":"weekly","remaining_fraction":0.125},{"window":"5h","enabled":false,"remaining_fraction":0}]}
    ]}}})"));
    check(ag.windows.size() == 1 && ag.windows[0].name == "Gemini Week" && ag.windows[0].usedPercent == 87.5,
          "agy grouped quotas");
    const auto legacy =
        provider::parseDaemon({}, Json::parse(R"({"userStatus":{"cascadeModelConfigData":{"clientModelConfigs":[
        {"label":"Gemini Pro","quotaInfo":{"remainingFraction":0.75}},
        {"label":"Gemini Argon","quotaInfo":{"remainingFraction":0}},
        {"label":"Claude Sonnet","quotaInfo":{"remainingFraction":0.5}},
        {"label":"GPT","quotaInfo":{"remainingFraction":0.2}},
        {"label":"Claude Disabled","disabled":true,"quotaInfo":{"remainingFraction":0}}]}}})"));
    check(legacy.windows.size() == 2 && legacy.windows[0].name == "Gemini" &&
              legacy.windows[0].usedPercent == 25 && legacy.windows[1].name == "Claude" &&
              legacy.windows[1].usedPercent == 80,
          "legacy daemon model pools");
    const auto paid = provider::parseDaemon({}, Json::parse(R"({"userStatus":{
        "planStatus":{"planInfo":{"planName":"Pro"}},
        "userTier":{"id":"g1-ultra-tier","name":"Google AI Ultra"}}})"));
    check(paid.tier == "Ultra", "daemon subscription tier takes precedence over the base plan");
    const auto named = provider::parseDaemon({}, Json::parse(R"json({"userStatus":{
        "planStatus":{"planInfo":{"planName":"Pro"}},"userTier":{"name":"Google AI Ultra (5x)"}}})json"));
    check(named.tier == "Ultra 5×", "daemon subscription tier name uses ACP formatting");
    auto hist = Json::parse(
        R"({"version":2,"samples":[{"t":9000000,"org":"test","u":{"sd":65}},{"t":8000000,"org":"test","u":{"sd":42}}]})");
    auto desktop = provider::historySample(hist, 9001);
    check(desktop.windows.size() == 1 && desktop.windows[0].usedPercent == 65 && desktop.fetchedEpoch == 9000,
          "latest desktop history");
    check(provider::historySample(hist, 16200).error.empty() &&
              provider::historySample(hist, 16201).error == "Open Claude Desktop to refresh",
          "two-hour desktop history boundary");
    hist.set("version", Json::num(1));
    check(provider::historySample(hist, 9001).windows.size() == 1, "legacy desktop history v1");
    hist.set("version", Json::num(3));
    check(provider::historySample(hist, 9001).windows.empty(), "unsupported desktop history");
    check(provider::displayTier(
              Json::parse(R"({"_meta":{"antigravity":{"tier":{"id":"g1-ultra-lite-tier"}}}})")) == "Ultra Lite",
          "ACP tier");
}

} // namespace qg::test

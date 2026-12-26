#include "api/activities/protocol.hpp"
#include "config.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {
    using namespace driscord;

    TEST(ActivityProtocol, AcceptsBoundedLocalPresentationWithoutInterpretingApplicationControls) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"publishPresentation","requestId":"ui-1","payload":{"token":"registration","mediaId":"piece-42","title":"Unknown app","actions":[{"id":"flip","label":"Flip"}]}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::PublishPresentation);
        ASSERT_TRUE(request->payload);
        for (const auto* payload : {"null", "[]", "true"}) {
            EXPECT_FALSE(activities::app_request(
                std::string(
                    R"({"source":"driscord-activity-app","type":"publishPresentation","requestId":"x","payload":)") +
                payload + "}"));
        }
    }

    TEST(ActivityProtocol, AcceptsBoundedActivityAudioStateWithoutInterpretingItsValues) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"publishAudio","requestId":"audio-state-1","payload":{"token":"registration","volume":0,"maximum":100,"muted":true,"ready":false}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::PublishAudio);
        EXPECT_EQ(request->request_id, "audio-state-1");
        ASSERT_TRUE(request->payload);
        EXPECT_NE(api::write(*request->payload).find("\"token\":\"registration\""), std::string::npos);
        for (const auto* payload : {"null", "[]", "true", "\"text\""}) {
            EXPECT_FALSE(activities::app_request(
                std::string(
                    R"({"source":"driscord-activity-app","type":"publishAudio","requestId":"invalid","payload":)") +
                payload + "}"));
        }
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"publishAudio","requestId":"missing"})"));
    }

    TEST(ActivityProtocol, AcceptsBoundedActivityVideoSourceStateWithoutInterpretingIt) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"publishVideo","requestId":"video-state-1","payload":{"token":"registration","sourceId":"source-1","kind":"video","ready":true,"width":1920,"height":1080,"lockAspectRatio":false}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::PublishVideo);
        EXPECT_EQ(request->request_id, "video-state-1");
        ASSERT_TRUE(request->payload);
        EXPECT_NE(api::write(*request->payload).find("\"sourceId\":\"source-1\""), std::string::npos);
        for (const auto* payload : {"null", "[]", "true", "\"text\""}) {
            EXPECT_FALSE(activities::app_request(
                std::string(
                    R"({"source":"driscord-activity-app","type":"publishVideo","requestId":"invalid","payload":)") +
                payload + "}"));
        }
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"publishVideo","requestId":"missing"})"));
    }

    TEST(ActivityProtocol, KeepsAnApplicationsCommandOpaque) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"move-1","payload":{"move":{"x":7,"y":2},"piece":"knight"}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::SendCommand);
        EXPECT_EQ(request->request_id, "move-1");
        ASSERT_TRUE(request->payload);
        EXPECT_EQ(api::write(*request->payload), R"({"move":{"x":7,"y":2},"piece":"knight"})");
    }

    TEST(ActivityProtocol, AudioActivationIsAnOpaqueLocalNoticeWithoutMuteAuthority) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"requestAudio","requestId":"audio-1"})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::RequestAudio);
        EXPECT_FALSE(request->payload);
    }

    TEST(ActivityProtocol, ProvidesOnlyScopedReadsSettingsCommandsAndAuthorization) {
        EXPECT_EQ(activities::app_request(R"({"source":"driscord-activity-app","type":"getContext","requestId":"ctx"})")
                      ->kind,
                  activities::RequestKind::GetContext);
        EXPECT_EQ(
            activities::app_request(R"({"source":"driscord-activity-app","type":"readState","requestId":"state"})")
                ->kind,
            activities::RequestKind::ReadState);
        const auto settings = activities::app_request(
            R"({"source":"driscord-activity-app","type":"readSettings","requestId":"settings","appId":"another-app"})");
        ASSERT_TRUE(settings);
        EXPECT_EQ(settings->kind, activities::RequestKind::ReadSettings);
        EXPECT_FALSE(settings->payload);
        for (const auto* type : {"network", "openUrl", "file", "leaveCall", "getToken"}) {
            EXPECT_FALSE(activities::app_request(std::string(R"({"source":"driscord-activity-app","type":")") + type +
                                                 R"(","requestId":"x"})"));
        }
    }

    TEST(ActivityProtocol, AcceptsPictureInPictureHostRequestWithoutPayload) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"requestPictureInPicture","requestId":"pip-1"})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::RequestPictureInPicture);
        EXPECT_EQ(request->request_id, "pip-1");
        EXPECT_FALSE(request->payload);
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"requestPictureInPicture","requestId":"pip-2","payload":{}})"));
    }

    TEST(ActivityProtocol, KeepsApplicationSettingsOpaqueAndRequiresAnObject) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"writeSettings","requestId":"settings-1","payload":{"layout":{"theme":"dark"},"items":[1,true,null],"appId":"application-data"}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::WriteSettings);
        ASSERT_TRUE(request->payload);
        EXPECT_EQ(api::write(*request->payload),
                  R"({"layout":{"theme":"dark"},"items":[1,true,null],"appId":"application-data"})");
        for (const auto* payload : {"[]", "null", "true", "\"text\""}) {
            EXPECT_FALSE(activities::app_request(
                std::string(
                    R"({"source":"driscord-activity-app","type":"writeSettings","requestId":"invalid","payload":)") +
                payload + "}"));
        }
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"writeSettings","requestId":"missing"})"));
        const auto large =
            std::string(
                R"({"source":"driscord-activity-app","type":"writeSettings","requestId":"large","payload":{"text":")") +
            std::string(activity_config::kCommandBytes, 'x') + R"("}})";
        EXPECT_FALSE(activities::app_request(large));
    }

    TEST(ActivityProtocol, KeepsAuthorizationDescriptorsLocalAndOpaque) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"openAuthorization","requestId":"login-1","payload":{"url":"https://login.example.test/authorize","redirectUri":"https://app.example.test/callback","state":"request-state-123456789","allowedOrigins":["https://identity.example.test"]}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::OpenAuthorization);
        EXPECT_EQ(request->request_id, "login-1");
        ASSERT_TRUE(request->payload);
        EXPECT_NE(api::write(*request->payload).find("https://login.example.test/authorize"), std::string::npos);
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"openAuthorization","requestId":"login-2","payload":[]})"));
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"openAuthorization","requestId":"login-3"})"));
    }

    TEST(ActivityProtocol, KeepsRuntimeRequestsOpaqueAndRequiresObjectParameters) {
        const auto request = activities::app_request(
            R"({"source":"driscord-activity-app","type":"runtimeRequest","requestId":"runtime-1","payload":{"method":"initialize","params":{"ticket":"opaque-private-ticket"}}})");
        ASSERT_TRUE(request);
        EXPECT_EQ(request->kind, activities::RequestKind::RuntimeRequest);
        ASSERT_TRUE(request->payload);
        EXPECT_NE(api::write(*request->payload).find("opaque-private-ticket"), std::string::npos);
        EXPECT_FALSE(activities::app_request(
            R"({"source":"driscord-activity-app","type":"runtimeRequest","requestId":"runtime-2","payload":[]})"));
    }

    TEST(ActivityProtocol, RejectsInvalidEnvelopesAndNonObjectPayloads) {
        for (const auto* message :
             {"not json",
              "[]",
              "null",
              R"({"source":"other-app","type":"getContext","requestId":"x"})",
              R"({"source":"driscord-activity-app","type":"getContext","requestId":""})",
              R"({"source":"driscord-activity-app","type":"getContext","requestId":"a\nb"})",
              R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"x"})",
              R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"x","payload":[]})",
              R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"x","payload":null})"}) {
            EXPECT_FALSE(activities::app_request(message)) << message;
        }
    }

    TEST(ActivityProtocol, LimitsUtf8BytesDepthAndNodeCount) {
        const auto large =
            std::string(
                R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"x","payload":{"text":")") +
            std::string(activity_config::kCommandBytes, 'x') + R"("}})";
        EXPECT_FALSE(activities::app_request(large));
        EXPECT_FALSE(activities::valid_request_id(std::string(activity_config::kRequestIdBytes + 1, 'x')));

        std::string deep = "{}";
        for (std::size_t depth = 0; depth <= activity_config::kJsonDepth; ++depth) deep = R"({"nested":)" + deep + "}";
        EXPECT_FALSE(activities::bounded_object(deep, activity_config::kCommandBytes));

        std::string many = R"({"items":[0)";
        for (std::size_t node = 0; node < activity_config::kJsonNodes; ++node) many += ",0";
        many += "]}";
        EXPECT_FALSE(activities::bounded_object(many, activity_config::kCommandBytes));
    }
} // namespace

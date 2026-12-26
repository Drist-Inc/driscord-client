#pragma once

#include "api/ApiClient.h"
#include "support/http_fixture.h"

namespace test_support {

    struct ApiHarness {
        ApiHarness() { api.setBaseUrl(http.baseUrl()); }

        HttpFixture http;
        QNetworkAccessManager network;
        ApiClient api{&network};
    };

} // namespace test_support

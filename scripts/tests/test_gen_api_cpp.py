"""Focused tests for generated C++ REST and WebSocket query operations."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "gen_api.py"
MODULE_SPEC = importlib.util.spec_from_file_location("gen_api_cpp_test_module", SCRIPT)
gen = importlib.util.module_from_spec(MODULE_SPEC)
sys.modules[MODULE_SPEC.name] = gen
MODULE_SPEC.loader.exec_module(gen)


class CppGeneratorTests(unittest.TestCase):
    def test_diagnostic_names_are_declared_operation_ids(self):
        spec = gen.Spec()
        spec.build()
        header, _ = gen.cpp_operations(spec)
        for op in spec.operations:
            with self.subTest(operation=op.name):
                self.assertEqual(op.name, op.explicit_name)
                if op.websocket:
                    name = gen.pascal(op.name.removesuffix("_get"))
                    self.assertIn(f'k{name}OperationId = "{op.name}";', header)
                else:
                    declaration = header.split(f"struct {gen.pascal(op.name)} {{", 1)[1].split("\n};", 1)[0]
                    self.assertIn(f'kOperationId = "{op.name}";', declaration)

    def test_server_invite_v2_contract(self):
        spec = gen.Spec()
        spec.build()
        operations = {op.name: op for op in spec.operations}
        expected = {
            "servers_invites_create_configured": ("post", "/servers/{server_id}/invites/configured", 201, "ConfiguredServerInvite"),
            "servers_invites_own_detailed": ("get", "/servers/{server_id}/invites/own/details", 200, "ServerInviteCollection"),
            "servers_invites_list_detailed": ("get", "/servers/{server_id}/invites/details", 200, "ServerInviteCollection"),
            "invites_accept_context": ("post", "/invites/{code}/accept-context", 200, "ContextualInviteAcceptance"),
        }
        for name, (method, path, status, reply) in expected.items():
            op = operations[name]
            self.assertEqual((op.method, op.path, op.success_status, op.reply.name), (method, path, status, reply))
        self.assertFalse(operations["servers_invites_create_configured"].retry_safe)
        self.assertEqual(operations["servers_invites_create"].reply.name, "ServerInvite")
        self.assertEqual(operations["servers_invites_own"].reply.name, "OwnServerInvite")
        self.assertEqual(operations["servers_invites_list"].reply.kind, "array")
        self.assertEqual(operations["invites_accept"].reply.name, "Server")
        legacy_routes = {
            "servers_invites_list": ("get", "/servers/{server_id}/invites"),
            "servers_invites_create": ("post", "/servers/{server_id}/invites"),
            "servers_invites_own": ("get", "/servers/{server_id}/invites/own"),
            "invites_accept": ("post", "/invites/{code}/accept"),
        }
        for name, route in legacy_routes.items():
            self.assertEqual((operations[name].method, operations[name].path), route)

        create = spec.structs["InviteCreateOptions"]
        fields = {field.name: field for field in create.fields}
        self.assertEqual(spec.enums[fields["lifetime"].type.name].values, ["30m", "1h", "6h", "12h", "1d", "7d", "14d", "30d", "never"])
        self.assertEqual(fields["lifetime"].type.default, "30d")
        self.assertFalse(fields["lifetime"].type.nullable)
        self.assertTrue(fields["max_uses"].type.nullable)
        self.assertEqual(fields["max_uses"].type.kind, "string")
        self.assertTrue(fields["target_channel_id"].type.nullable)
        self.assertFalse(fields["max_uses"].required)
        self.assertFalse(fields["target_channel_id"].required)
        detailed = spec.structs["ConfiguredServerInvite"]
        detailed_fields = {field.name: field for field in detailed.fields}
        self.assertEqual(detailed_fields["max_uses"].type.kind, "string")
        self.assertEqual(detailed_fields["uses_count"].type.kind, "string")
        self.assertEqual(spec.enums[detailed_fields["status"].type.name].values, ["active", "expired", "exhausted"])
        self.assertFalse(detailed_fields["status"].type.nullable)
        self.assertEqual(detailed_fields["max_uses"].type.limits["pattern"], "^[1-9][0-9]*$")
        self.assertEqual(detailed_fields["uses_count"].type.limits["pattern"], "^(0|[1-9][0-9]*)$")
        collection_fields = {field.name: field for field in spec.structs["ServerInviteCollection"].fields}
        self.assertEqual(collection_fields["items"].type.kind, "array")
        self.assertEqual(collection_fields["items"].type.items.name, "ConfiguredServerInvite")
        self.assertEqual(collection_fields["server_time"].type.fmt, "date-time")
        acceptance_fields = {field.name: field for field in spec.structs["ContextualInviteAcceptance"].fields}
        self.assertEqual(acceptance_fields["server"].type.name, "Server")
        self.assertEqual(acceptance_fields["target_channel_id"].type.scalar, "ChannelId")
        self.assertTrue(acceptance_fields["target_channel_id"].type.nullable)

        generated = gen.outputs(Path("cpp"))
        operations_h = generated[Path("cpp/operations.hpp")]
        schemas_h = generated[Path("cpp/schemas.hpp")]
        self.assertIn("static constexpr bool kRetrySafe = false;", operations_h)
        self.assertIn("std::optional<driscord::api::Nullable<std::string>> max_uses", schemas_h)
        self.assertIn("driscord::api::Nullable<std::string> max_uses", schemas_h)
        self.assertIn("std::string uses_count", schemas_h)

    def test_rest_decode_initializes_fields_in_declaration_order(self):
        spec = gen.Spec()
        spec.build()
        spec.operations.append(gen.Operation(
            file="docs/api/test.yaml",
            method="post",
            path="/servers/{server_id}/test",
            name="contract_test_post",
            params=[gen.Param("server_id", gen.Type("int"))],
            query=[gen.Field("client_version", gen.Type("string"), False)],
            body="json",
            body_type=gen.Type("string"),
            reply=gen.Type("string"),
            service="rest",
        ))

        _, operations_cpp = gen.cpp_operations(spec)

        start = operations_cpp.index("return ContractTestPost {")
        end = operations_cpp.index("};", start)
        initializer = operations_cpp[start:end]
        self.assertLess(initializer.index(".server_id ="), initializer.index(".body ="))
        self.assertLess(initializer.index(".body ="), initializer.index(".client_version ="))

    def test_optional_rest_and_websocket_queries_are_generated(self):
        outputs = gen.outputs(Path("cpp"))
        operations_h = outputs[Path("cpp/operations.hpp")]
        operations_cpp = outputs[Path("cpp/operations.cpp")]

        self.assertIn("std::optional<std::string> client_version", operations_h)
        self.assertIn("std::optional<bool> client_beta", operations_h)
        self.assertIn("struct ActivitySocketQuery", operations_h)
        self.assertIn("std::optional<bool> client_beta", operations_h)
        self.assertIn('append_query(target, "client_beta", *op.client_beta)', operations_cpp)
        self.assertIn('query_parameter(request.path, "client_beta")', operations_cpp)
        self.assertIn('append_query(target, "client_beta", *query.client_beta)', operations_cpp)


if __name__ == "__main__":
    unittest.main()

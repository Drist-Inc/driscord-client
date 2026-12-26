"""Generate variant fixtures using the production schema generator."""

import runpy
import sys
from pathlib import Path

generator = Path(__file__).resolve().parents[4] / "scripts/gen_api.py"
codegen = runpy.run_path(str(generator))
original_sources = codegen["source_files"]
fixture = Path(__file__).resolve().with_name("variants.yaml")
codegen["Spec"].__init__.__globals__["source_files"] = lambda: [*original_sources(), fixture]
spec = codegen["Spec"]()
spec.build()
assert spec.ordered().index("ObjectUnion") < spec.ordered().index("ObjectChoice")
fixture_file = codegen["rel"](fixture)
spec.structs = {name: value for name, value in spec.structs.items() if value.named.file == fixture_file}
spec.unions = {}
spec.enums = {name: value for name, value in spec.enums.items() if value.file == fixture_file}
spec.scalars = {name: value for name, value in spec.scalars.items() if value[0].file == fixture_file}
spec.ids = {}
text = codegen["cpp_schemas"](spec)[0]
output = Path(sys.argv[1])
if not output.exists() or output.read_text() != text:
    output.write_text(text)

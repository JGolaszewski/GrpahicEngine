"""Tests that the runtime is pinned to the PRISM v1.1 component contract."""

from __future__ import annotations

import copy
import json
import tempfile
import unittest
from pathlib import Path

from download_prism_models import MANIFEST, load_manifest


class PrismModelManifestTests(unittest.TestCase):
    def test_pins_only_the_current_prism_release_and_its_direct_graph_names(self) -> None:
        manifest = load_manifest(MANIFEST)
        prism_assets = [asset for asset in manifest["assets"] if asset["name"].startswith(("retriever", "vae_decoder"))]
        self.assertEqual({asset["release_tag"] for asset in prism_assets}, {"prism-onnx-v1.1.0"})
        self.assertEqual(
            {asset["name"] for asset in prism_assets},
            {"retriever.onnx", "retriever.onnx.data", "vae_decoder.onnx", "vae_decoder.onnx.data"},
        )
        self.assertEqual(
            set(manifest["onnx_contracts"]["vae_decoder.onnx"]["outputs"]),
            {"zernike_coefficients", "residual_grid", "ndf_grid_flat"},
        )
        self.assertEqual(manifest["decoder_contract"]["contract_version"], 2)

    def test_rejects_a_manifest_that_uses_the_previous_prism_release(self) -> None:
        manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
        legacy = copy.deepcopy(manifest)
        next(asset for asset in legacy["assets"] if asset["name"] == "retriever.onnx")["release_tag"] = (
            "prism-onnx-128x128-v1.0.0"
        )
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "legacy.json"
            path.write_text(json.dumps(legacy), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "unapproved upstream release"):
                load_manifest(path)


if __name__ == "__main__":
    unittest.main()

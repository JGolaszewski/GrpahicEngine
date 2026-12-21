# PRISM NDF generation in the Inspector

Select a mesh with a reusable material asset and choose **PRISM generated NDF** in the Inspector. Enter a text description and select directional mode when the distribution should use PRISM's directional conditioning. The Editor starts an asynchronous request and polls immutable status snapshots on the UI thread; no worker callback accesses ImGui or material state.

**NDF diagnostics** shows a heatmap and sphere diagram of the staged or saved distribution. **Camera Preview** shows the scene lighting and refreshes after applying a prediction or editing a saved PRISM setting. **Cancel generation** requests cancellation and ignores a late result if the selection changed. **Discard prediction** restores the saved distribution when one exists.

The **Generation time** breakdown shows elapsed milliseconds for prompt tokenization, text encoding, latent retrieval, NDF decoding, Zernike fitting, and projected-energy normalization. Rows appear as stages finish. The total sums those stages and excludes queue time, model and tokenizer startup, Inspector preview drawing, and applying or saving the material. Failed or cancelled requests show a subtotal for the stages they finished.

**Apply to material** is the only operation that commits a generated preview. It saves the material document first, then updates every scene mesh using that shared material and records one undo step. A failed save or shared-user update rolls back the asset and scene copies and leaves the command history unchanged. Undo and redo save and propagate the corresponding complete material document. If the selected entity or material differs from the request's origin, Apply is rejected as stale.

The model runtime is optional. Builds without it keep ordinary material rendering and saved PRISM payloads available, while the Inspector reports that generation is unavailable.

**Smooth reconstructed NDF** applies a positive five-tap binomial filter along both axes before rendering. The filter
renormalizes the footprint at the disk boundary, then normalizes projected NDF energy. It uses the selected basis-only
or full reconstruction and preserves the raw model coefficients and residual. The filtered path samples the cooked
distribution in both direct lighting and IBL. Residual UV, mip and horizon options apply to the unfiltered path.

Turning directional conditioning off leaves the anisotropy control unspecified unless the prompt sets it. The model
can still predict an azimuth-dependent NDF. A prompt roughness control targets the predicted distribution, while the
material's Roughness setting is a separate renderer control.

PRISM generation changes the NDF only. The existing material supplies base color, metallic, Fresnel parameters,
emission and textures. To compare distributions in rendered metals, keep those properties and the light fixed.

**Enforce rotational isotropy** azimuthally averages the selected NDF and makes its lookup depend only on the
projected radius. It works with basis-only or full reconstruction without retraining and does not change model data.

**Local ring filter** blends the disk-aware five-tap filter only across a detected dip and rebound in a near-circular
lobe. A setting of zero disables it. Positive strength takes precedence over whole-grid smoothing and leaves a
directional lobe or a profile without a detected ring alone. The result is projected-normalized, and the original
prediction stays editable. This setting can be used with or without the signed residual.

**Single-lobe suppression** fits a smooth, centered elliptical lobe to the first half-height crossings of the
reconstructed NDF. Use **1.00** to retain only that lobe, or lower strengths to blend back the source distribution.
It preserves approximate widths and orientation, renormalizes the projected energy, and applies to direct lights
and environment lighting. Positive values take precedence over local and whole-grid smoothing. This option can
remove intentional secondary structure as well as rings. Existing materials default to **0.00**.

With **Enforce rotational isotropy** on, select **Preserve highlight profile** as the **Single-lobe method**
to suppress outward rebounds while retaining the original central falloff. At strength **1.00** the cooked
radial profile cannot rise outward. Projected-energy normalization can change the peak intensity.

**Direct-light NDF antialiasing** averages 16 samples of the complete NDF over the projected pixel footprint in
the shading frame. It includes the selected basis/residual, centering, isotropy and smoothing before sampling.
Exterior disk coverage contributes zero. The setting affects direct-light D, while IBL still integrates over
incident directions. The diagnostic heatmap shows the underlying distribution at level zero.

**Environment samples** selects 128, 512 or 2048 deterministic samples for PRISM specular IBL. Higher counts
refine the incident-light integral for narrow reflections or sharp HDR environments at a higher GPU cost. Older
materials retain 128 samples. The setting does not affect direct-light sampling.

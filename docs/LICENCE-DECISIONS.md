# Therum — Licence Decisions Remaining (Gary's calls, exactly)

Status: NOT RELEASE-READY. Packaging/CI/site/tracker/benchmark preparation is
done so that the decisions below are the only licence blockers. Nothing is
published, and no `LICENSE` file has been invented on Gary's behalf.

## Decision 1 — JUCE licence tier confirmation
Confirm in writing that Therum ships under the JUCE Starter (free) tier:
- Free JUCE first (Gary's standing direction). Starter covers free products
  under its revenue cap; confirm Therum (free, no activation) qualifies and
  whether any JUCE attribution/splash requirement applies to the build.
- If Starter terms are not acceptable, the alternative is a paid JUCE tier —
  Gary decides, nobody else.

## Decision 2 — VST3 SDK licence route
- Cleanest route: build with JUCE >= 8.0.11, whose bundled VST3 SDK terms
  avoid the older separate Steinberg agreement path. CI already pins
  `JUCE_REF: 8.0.11` (.github/workflows/build.yml, release.yml).
- Gary confirms that route, or directs a different JUCE version / a direct
  Steinberg VST3 SDK agreement instead.

## Decision 3 — Repository licence
Choose the licence for this repository's own code and content, e.g.:
- a permissive licence (MIT / BSD-3-Clause), or
- a copyleft licence (GPL-3.0 — note JUCE's own GPL option interacts here), or
- all-rights-reserved / source-available with no reuse grant.
Until Gary chooses, there is deliberately no `LICENSE` file, and the README's
existing note ("no LICENSE yet — JUCE licence decision is Gary's") stands.
Content (presets/wavetables) licence wording follows the same decision.

## Not licence decisions (already settled, recorded for completeness)
- Free forever, no activation/licence key/trial/paywall in the product.
- No AI declared in any submission, form, registry or listing; answer
  "No AI" where a form asks and submit anyway.
- No Muse referral on the site, repo, DMG or submissions.
- Signing: Developer ID / Windows code-signing certificate availability is a
  practical decision for Gary; unsigned builds state the Gatekeeper /
  SmartScreen limitation plainly (scripts/package_macos.sh,
  scripts/package_windows.ps1).

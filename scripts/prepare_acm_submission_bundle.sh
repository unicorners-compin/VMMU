#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${OUT_DIR:-/tmp/vmmu_acm_submission_$(date +%Y%m%d_%H%M%S)}"
BUNDLE_DIR="${OUT_DIR}/bundle"

mkdir -p "${BUNDLE_DIR}/docs/submission"
mkdir -p "${BUNDLE_DIR}/docs/dev/reports"
mkdir -p "${BUNDLE_DIR}/scripts"

copy_if_exists() {
  local p="$1"
  if [[ -f "${ROOT_DIR}/${p}" ]]; then
    mkdir -p "${BUNDLE_DIR}/$(dirname "${p}")"
    cp "${ROOT_DIR}/${p}" "${BUNDLE_DIR}/${p}"
  fi
}

# Submission pack
for f in \
  docs/submission/acm-sys-v1/00_README.md \
  docs/submission/acm-sys-v1/01_submission_checklist_zh.md \
  docs/submission/acm-sys-v1/02_paper_outline_zh.md \
  docs/submission/acm-sys-v1/03_evidence_index.md \
  docs/submission/acm-sys-v1/04_artifact_repro_guide.md \
  docs/submission/acm-sys-v1/05_anonymity_ethics_checklist.md \
  docs/submission/acm-sys-v1/06_timeline_and_roles.md \
  docs/dev/memory-model-v1.md \
  spec.md \
  scripts/test_m0_semantics_guards.sh \
  scripts/test_100_region_correctness.sh \
  scripts/test_policy_daemon_failclose.sh \
  docs/dev/reports/2026-03-05_165747-dpdk-vs-tcp-bulk-boundary.md \
  docs/dev/reports/2026-03-05_174520-m0-semantics-guards.md
 do
  copy_if_exists "$f"
 done

MANIFEST="${BUNDLE_DIR}/MANIFEST.txt"
{
  echo "VMMU ACM submission bundle"
  echo "generated_at=$(date -Iseconds)"
  echo "repo=${ROOT_DIR}"
  echo
  echo "included_files:"
  (cd "${BUNDLE_DIR}" && find . -type f | sort)
} > "${MANIFEST}"

TAR_PATH="${OUT_DIR}/vmmu_acm_submission_bundle.tar.gz"
(cd "${BUNDLE_DIR}" && tar -czf "${TAR_PATH}" .)

echo "OUT_DIR=${OUT_DIR}"
echo "BUNDLE_DIR=${BUNDLE_DIR}"
echo "TAR_PATH=${TAR_PATH}"
echo "MANIFEST=${MANIFEST}"

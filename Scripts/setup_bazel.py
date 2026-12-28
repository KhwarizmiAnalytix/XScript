# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

"""Build, test, package, and collect coverage for XScript with Bazel."""

import sys

from helpers.bazel import argument_parser as parser, dispatch

__all__ = ["parser", "dispatch"]


if __name__ == "__main__":
    sys.exit(dispatch(sys.argv[1:]))

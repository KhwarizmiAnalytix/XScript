# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

"""Configure, build, test and install XScript with CMake."""

import sys

from helpers.cmake import commands, main, parser

__all__ = ["commands", "main", "parser"]


if __name__ == "__main__":
    sys.exit(main())

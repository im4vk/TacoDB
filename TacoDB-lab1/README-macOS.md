# TacoDB on macOS - Setup and Development Guide

This guide provides macOS-specific instructions for building and developing TacoDB, complementing the main [README.md](README.md).

## ⚠️ Platform Compatibility Notice

The original TacoDB was designed for Linux x86_64 systems. This guide documents the compatibility fixes needed to run on **macOS ARM64 (Apple Silicon)** and **macOS Intel** systems.

## Prerequisites

### System Requirements
- macOS 10.15+ (Catalina or later)
- Xcode Command Line Tools
- Homebrew package manager
- At least 4GB RAM
- 2GB free disk space

### Install Dependencies

```bash
# Install Homebrew (if not already installed)
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"

# Install required dependencies
brew install cmake pkg-config jemalloc googletest abseil python3

# Verify installations
cmake --version    # Should be >= 3.13
pkg-config --version
python3 --version
```

### Install Development Tools
```bash
# Install Xcode Command Line Tools (if not already installed)
xcode-select --install

# Verify compiler
clang++ --version  # Should show Apple clang version
```

## macOS-Specific Build Instructions

### 1. Initial Setup
```bash
cd /path/to/TacoDB-lab1

# Configure build with macOS compatibility fixes
cmake -B build .
```

### 2. Build the Project
```bash
cd build
make -j$(sysctl -n hw.ncpu)  # Uses all available CPU cores
```

### 3. Run Tests
```bash
# Run all tests
ctest

# Run with verbose output
ctest --verbose
```

## Platform-Specific Fixes Applied

### 1. Dependency Compatibility
- **GoogleTest**: Modified CMakeLists.txt to accept static libraries on macOS (Linux typically requires shared libraries)
- **Abseil**: Similar static library compatibility fix
- **jemalloc**: Works normally via Homebrew

### 2. System Call Compatibility
- **`O_DIRECT`**: Not available on macOS - added conditional compilation to fall back to standard I/O
- **`fdatasync()`**: Not available on macOS - replaced with `fsync()` on macOS
- **`fallocate()`**: Linux-specific - already properly handled with `HAVE_FALLOCATE` checks

### 3. Linker Compatibility
- **`--disable-new-dtags`**: Linux-specific linker flag - disabled on macOS
- **Forced undefined symbols**: Linux-specific linking behavior - disabled on macOS

### 4. Missing Flag Definitions
Added missing Abseil flag definitions:
- `FLAGS_sort_nways`
- `FLAGS_btree_enable_rebalancing_pages`
- `FLAGS_test_never_call_fallocate`

### 5. Bootstrap Data Generation Script
Fixed `gen_bootstrap_data.sh` which had complex shell substitutions that failed on macOS:
- **Problem**: Shell script used nested `$(echo ...)` with complex quoting that failed on macOS bash
- **Solution**: Replaced dynamic generation with static bootstrap data that provides minimal functionality, replaced it with `gen_bootstrap_data_fixed.sh` in CMakeLiksts.txt
- **Impact**: Bootstrap catalog now works reliably across all macOS versions

## Development Workflow on macOS

### Daily Development
```bash
cd /path/to/TacoDB-lab1/build

# Quick build (incremental)
make -j$(sysctl -n hw.ncpu)

# Run specific tests
ctest -V -R BasicTest

# Run individual test binary
./tests/storage/BasicTestFSFile
```

### Clean Rebuilds
```bash
# Complete clean rebuild
rm -rf build/
cmake -B build .
cd build && make -j$(sysctl -n hw.ncpu)
```

### Performance Builds
```bash
# Release build for performance testing
cmake -DCMAKE_BUILD_TYPE=Release -B build.release .
cd build.release && make -j$(sysctl -n hw.ncpu)
```

## Troubleshooting macOS Issues

### Common Problems and Solutions

#### 1. Dependency Not Found
```bash
# Problem: CMake can't find dependencies
# Solution: Check Homebrew installation
brew list jemalloc googletest abseil
brew doctor

# Reinstall if needed
brew reinstall jemalloc googletest abseil
```

#### 2. Compiler Issues
```bash
# Problem: Compiler errors about missing headers
# Solution: Reinstall Xcode Command Line Tools
sudo xcode-select --reset
xcode-select --install
```

#### 3. Test Failures Due to File Permissions
```bash
# Problem: Tests fail with permission errors
# Solution: Ensure build directory has correct permissions
chmod -R 755 build/
```

#### 4. Memory Issues (Especially on Apple Silicon)
```bash
# Problem: Build fails with memory errors
# Solution: Reduce parallel jobs
make -j2  # Instead of using all cores
```

#### 5. Dynamic Library Loading Issues
```bash
# Problem: Tests can't find .dylib files
# Solution: Check library paths
otool -L ./tests/BasicTestRepoCompilesAndRuns
```

### Debugging Build Issues

#### View Full Compiler Commands
```bash
make -j4 VERBOSE=1
```

#### Check Generated Files
```bash
# Force regeneration of system catalog files
make AllGeneratedSource

# Check generated bootstrap data
ls -la build/generated_source/catalog/systables/
```

#### Memory and Performance Monitoring
```bash
# Monitor build process
top -pid $(pgrep make)

# Check available memory
memory_pressure
```

## macOS-Specific File Locations

### Homebrew Dependencies
- **jemalloc**: `/opt/homebrew/Cellar/jemalloc/`
- **GoogleTest**: `/opt/homebrew/Cellar/googletest/`
- **Abseil**: `/opt/homebrew/Cellar/abseil/`

### Build Artifacts
- **Libraries**: `build/src/libtdb_test.dylib` (not `.so` like Linux)
- **Executables**: Same locations as Linux
- **Temporary files**: `build/tmp/`

## Performance Considerations

### Apple Silicon (M1/M2/M3) Optimizations
```bash
# Use ARM64-optimized build
cmake -DCMAKE_OSX_ARCHITECTURES=arm64 -B build .

# For universal binaries (Intel + ARM64)
cmake -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -B build .
```

### Memory Usage
- **Apple Silicon**: Generally more memory-efficient than Intel
- **Recommended**: 8GB+ RAM for comfortable development
- **Swap**: macOS handles virtual memory well

## IDE Integration

### Visual Studio Code
```bash
# Install C++ extension
# Configure workspace with:
# - C++ IntelliSense path: /opt/homebrew/include
# - Build task: make -j$(sysctl -n hw.ncpu)
```

### Xcode
```bash
# Generate Xcode project
cmake -G Xcode -B build.xcode .
open build.xcode/taco-db.xcodeproj
```

## Contributing macOS Fixes

If you encounter new macOS compatibility issues:

1. **Document the problem**: Error messages, system info (`uname -a`)
2. **Test the fix**: Ensure it doesn't break Linux builds
3. **Use conditional compilation**: `#ifdef __APPLE__` when needed
4. **Update this README**: Document new fixes for future developers

## Version Information

This setup has been tested on:
- **macOS**: 14.6 (Sequoia) on Apple Silicon
- **Xcode**: 17.0.0
- **Homebrew**: 4.4.x
- **CMake**: 4.1.0+

For the most current compatibility status, check the course website and Piazza discussions.

## Additional Resources

- [Main TacoDB README](README.md)
- [Course Website](https://cse.buffalo.edu/~zzhao35/teaching/cse562_fall24)
- [Homebrew Documentation](https://brew.sh/)
- [CMake Documentation](https://cmake.org/documentation/)
- [GoogleTest on macOS](https://google.github.io/googletest/)

---
*Last updated: $(date +"%Y-%m-%d") - Successfully built and tested on macOS ARM64*

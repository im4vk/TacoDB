# TacoDB Docker Development Environment

This directory contains a complete Docker-based development environment for TacoDB, providing a clean Ubuntu Linux environment with all necessary dependencies pre-installed.

## 🚀 Quick Start

### Prerequisites
- [Docker](https://docs.docker.com/get-docker/) installed on your system
- [Docker Compose](https://docs.docker.com/compose/install/) (usually included with Docker)

### Setup and Run

1. **Build and start the environment:**
   ```bash
   ./setup-docker-env.sh start
   ```

2. **Enter the development container:**
   ```bash
   ./setup-docker-env.sh shell
   ```

3. **Inside the container, build TacoDB:**
   ```bash
   tacodb-build
   ```

4. **Run tests:**
   ```bash
   tacodb-test
   ```

## 📋 Available Commands

### Container Management
```bash
./setup-docker-env.sh start     # Start the development environment
./setup-docker-env.sh stop      # Stop the development environment
./setup-docker-env.sh restart   # Restart the environment
./setup-docker-env.sh shell     # Enter the development container
./setup-docker-env.sh logs      # View container logs
./setup-docker-env.sh clean     # Clean up everything
```

### Inside the Container
```bash
tacodb-build    # Build TacoDB (equivalent to: cmake -B build . && cd build && make -j$(nproc))
tacodb-test     # Run all tests (equivalent to: cd build && ctest)
tacodb-clean    # Clean build artifacts (equivalent to: rm -rf build)
```

## 🛠️ Development Workflow

### Typical Development Session

1. **Start the environment:**
   ```bash
   ./setup-docker-env.sh start
   ./setup-docker-env.sh shell
   ```

2. **Inside the container:**
   ```bash
   # Build the project
   tacodb-build
   
   # Run tests
   tacodb-test
   
   # Make changes to your code (files are mounted from host)
   # Then rebuild
   tacodb-build
   
   # Run specific tests
   cd build
   ctest -R BasicTestFSFile
   
   # View available test targets
   make help
   ```

3. **Exit when done:**
   ```bash
   exit  # Leave container
   ./setup-docker-env.sh stop  # Stop environment
   ```

### Working with Your Code

- **Code Persistence**: Your TacoDB source code is mounted from the host, so changes persist
- **Build Cache**: Build artifacts are stored in a Docker volume for faster rebuilds
- **History**: Bash history is preserved between container sessions

## 🐳 Container Details

### Base Image
- **OS**: Ubuntu 22.04 LTS
- **User**: `developer` (non-root with sudo access)
- **Working Directory**: `/workspace/tacodb`

### Installed Dependencies
- **Build Tools**: gcc, g++, cmake, make, pkg-config
- **Languages**: C++17 support, Python3
- **Libraries**: 
  - jemalloc (memory allocator)
  - GoogleTest (testing framework)
  - Google Abseil (C++ libraries)
- **Development Tools**: git, vim, nano, tree, htop

### Environment Variables
- `CC=gcc`
- `CXX=g++`
- `PYTHONPATH=/workspace`

## 📁 Directory Structure

```
TacoDB-lab1/
├── Dockerfile                 # Container definition
├── docker-compose.yml         # Multi-container orchestration
├── setup-docker-env.sh        # Management script
├── README-Docker.md           # This file
├── TacoDB-lab1/               # Lab1 source code
├── TacoDB-lab2/               # Lab2 source code
└── apply-macos-fixes-to-lab2.sh
```

## 🔧 Customization

### Modifying the Container

1. **Edit the Dockerfile** to add new dependencies
2. **Rebuild the image:**
   ```bash
   ./setup-docker-env.sh clean
   ./setup-docker-env.sh start
   ```

### Adding Your Own Scripts

Place custom scripts in the container's `~/bin` directory (they'll be in PATH automatically).

### Port Mapping

The container exposes port 8080 by default. Modify `docker-compose.yml` to add more ports if needed.

## 🐛 Troubleshooting

### Container Won't Start
```bash
# Check Docker status
docker ps -a

# View container logs
./setup-docker-env.sh logs

# Clean and rebuild
./setup-docker-env.sh clean
./setup-docker-env.sh start
```

### Build Issues
```bash
# Inside container, clean and rebuild
tacodb-clean
tacodb-build

# Check dependencies
apt list --installed | grep -E "(cmake|gcc|jemalloc|gtest)"
```

### Permission Issues
```bash
# Fix ownership (run on host)
sudo chown -R $USER:$USER .
```

## 🎯 Benefits of Docker Environment

1. **Clean Linux Environment**: Test TacoDB in its native target environment
2. **Reproducible Builds**: Consistent environment across different machines
3. **Isolation**: No conflicts with host system dependencies
4. **Easy Reset**: Quick cleanup and fresh start capability
5. **Team Collaboration**: Share exact same development environment
6. **No macOS Compatibility Issues**: Run original TacoDB code without modifications

## 🔄 Comparison with macOS Setup

| Aspect | macOS (Native) | Docker (Linux) |
|--------|----------------|----------------|
| **Setup Time** | Longer (compatibility fixes) | Faster (pre-configured) |
| **Compatibility** | Requires fixes | Native Linux environment |
| **Performance** | Native speed | Near-native with Docker |
| **Isolation** | Affects host system | Completely isolated |
| **Portability** | macOS specific | Works on any Docker host |

This Docker environment is perfect for:
- Testing TacoDB in its intended Linux environment
- Avoiding platform-specific issues
- Quick setup on new machines
- Collaborative development with consistent environments

# TacoDB Development Container
# Ubuntu-based container with all dependencies for building and testing TacoDB

FROM ubuntu:22.04

# Avoid interactive prompts during package installation
ENV DEBIAN_FRONTEND=noninteractive

# Set working directory
WORKDIR /workspace

# Update package list and install essential build tools
RUN apt-get update && apt-get install -y \
    # Build essentials
    build-essential \
    cmake \
    pkg-config \
    git \
    # Python and tools
    python3 \
    python3-pip \
    # Required libraries
    libjemalloc-dev \
    libgtest-dev \
    libgmock-dev \
    libabsl-dev \
    # Development utilities
    vim \
    nano \
    htop \
    tree \
    curl \
    wget \
    # Clean up to reduce image size
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

# Install additional development tools
RUN pip3 install --no-cache-dir \
    setuptools \
    wheel

# Set environment variables for development
ENV CC=gcc
ENV CXX=g++
ENV PYTHONPATH=/workspace

# Create a non-root user for development
RUN useradd -m -s /bin/bash developer && \
    usermod -aG sudo developer && \
    echo "developer ALL=(ALL) NOPASSWD:ALL" >> /etc/sudoers

# Set up the workspace with proper permissions
RUN chown -R developer:developer /workspace

# Switch to developer user
USER developer

# Set up bash prompt and aliases for better UX
RUN echo 'export PS1="\[\033[01;32m\]\u@tacodb-dev\[\033[00m\]:\[\033[01;34m\]\w\[\033[00m\]\$ "' >> ~/.bashrc && \
    echo 'alias ll="ls -alF"' >> ~/.bashrc && \
    echo 'alias la="ls -A"' >> ~/.bashrc && \
    echo 'alias l="ls -CF"' >> ~/.bashrc && \
    echo 'alias build="cmake -B build . && cd build && make -j\$(nproc)"' >> ~/.bashrc && \
    echo 'alias test-all="cd build && ctest"' >> ~/.bashrc && \
    echo 'alias clean-build="rm -rf build && mkdir build"' >> ~/.bashrc

# Create helpful scripts for TacoDB development
RUN mkdir -p ~/bin

# Create a build script
RUN cat > ~/bin/tacodb-build << 'EOF'
#!/bin/bash
set -e
echo "🏗️  Building TacoDB..."
if [ ! -d "build" ]; then
    echo "Creating build directory..."
    mkdir build
fi
cmake -B build .
cd build
make -j$(nproc)
echo "✅ Build completed successfully!"
EOF

# Create a test script
RUN cat > ~/bin/tacodb-test << 'EOF'
#!/bin/bash
set -e
if [ ! -d "build" ]; then
    echo "❌ Build directory not found. Run tacodb-build first."
    exit 1
fi
echo "🧪 Running TacoDB tests..."
cd build
ctest
echo "✅ All tests completed!"
EOF

# Create a clean script
RUN cat > ~/bin/tacodb-clean << 'EOF'
#!/bin/bash
echo "🧹 Cleaning build artifacts..."
rm -rf build
echo "✅ Clean completed!"
EOF

# Make scripts executable
RUN chmod +x ~/bin/tacodb-*

# Add ~/bin to PATH
RUN echo 'export PATH="$HOME/bin:$PATH"' >> ~/.bashrc

# Set the default shell to bash
SHELL ["/bin/bash", "-c"]

# Expose any ports if needed (for future web interfaces)
EXPOSE 8080

# Set the default command
CMD ["/bin/bash"]

# Add labels for better Docker image management
LABEL maintainer="TacoDB Developer"
LABEL description="Ubuntu development environment for TacoDB database system"
LABEL version="1.0"

#!/bin/bash

# TacoDB Docker Environment Setup Script
# This script helps you get started with TacoDB development in Docker

set -e

echo "🐳 Setting up TacoDB Docker Development Environment"
echo "=================================================="

# Check if Docker is installed
if ! command -v docker &> /dev/null; then
    echo "❌ Docker is not installed. Please install Docker first:"
    echo "   https://docs.docker.com/get-docker/"
    exit 1
fi

# Check if Docker Compose is available
if ! command -v docker-compose &> /dev/null && ! docker compose version &> /dev/null; then
    echo "❌ Docker Compose is not available. Please install Docker Compose:"
    echo "   https://docs.docker.com/compose/install/"
    exit 1
fi

# Function to use docker compose (handles both v1 and v2 syntax)
docker_compose() {
    if command -v docker-compose &> /dev/null; then
        docker-compose "$@"
    else
        docker compose "$@"
    fi
}

echo "✅ Docker and Docker Compose are available"
echo ""

# Build the Docker image
echo "🏗️  Building TacoDB development image..."
docker_compose build

echo ""
echo "🚀 TacoDB Docker environment is ready!"
echo ""
echo "📋 Available commands:"
echo ""
echo "  🔧 Start development environment:"
echo "     ./setup-docker-env.sh start"
echo ""
echo "  🛑 Stop development environment:"
echo "     ./setup-docker-env.sh stop"
echo ""
echo "  🔄 Restart development environment:"
echo "     ./setup-docker-env.sh restart"
echo ""
echo "  💻 Enter development container:"
echo "     ./setup-docker-env.sh shell"
echo ""
echo "  🏗️  Build TacoDB in container:"
echo "     ./setup-docker-env.sh build"
echo ""
echo "  🧪 Run tests in container:"
echo "     ./setup-docker-env.sh test"
echo ""
echo "  📝 View container logs:"
echo "     ./setup-docker-env.sh logs"
echo ""
echo "  🧹 Clean up everything:"
echo "     ./setup-docker-env.sh clean"
echo ""

# Handle command line arguments
case "${1:-help}" in
    start)
        echo "🚀 Starting TacoDB development environment..."
        docker_compose up -d
        echo "✅ Environment started! Use './setup-docker-env.sh shell' to enter."
        ;;
    
    stop)
        echo "🛑 Stopping TacoDB development environment..."
        docker_compose down
        echo "✅ Environment stopped!"
        ;;
    
    restart)
        echo "🔄 Restarting TacoDB development environment..."
        docker_compose down
        docker_compose up -d
        echo "✅ Environment restarted!"
        ;;
    
    shell)
        echo "💻 Entering TacoDB development container..."
        echo "   Use 'exit' to leave the container"
        echo "   Available commands: tacodb-build, tacodb-test, tacodb-clean"
        echo ""
        docker_compose exec tacodb-dev /bin/bash
        ;;
    
    build)
        echo "🏗️  Building TacoDB in container..."
        docker_compose exec tacodb-dev tacodb-build
        ;;
    
    test)
        echo "🧪 Running TacoDB tests in container..."
        docker_compose exec tacodb-dev tacodb-test
        ;;
    
    logs)
        echo "📝 Showing container logs..."
        docker_compose logs -f tacodb-dev
        ;;
    
    clean)
        echo "🧹 Cleaning up Docker environment..."
        docker_compose down -v
        docker rmi tacodb-dev:latest 2>/dev/null || true
        echo "✅ Cleanup completed!"
        ;;
    
    help|*)
        echo "ℹ️  Run this script with one of the commands shown above"
        ;;
esac

# Contribution Guidelines

Thank you for your interest in contributing to PKGi+ Ultimate!

## 📋 Table of Contents

- [Code of Conduct](#code-of-conduct)
- [Getting Started](#getting-started)
- [Development Workflow](#development-workflow)
- [Coding Standards](#coding-standards)
- [Testing](#testing)
- [Pull Request Process](#pull-request-process)

## 🤝 Code of Conduct

This project adheres to a code of conduct. Please be respectful and constructive in all interactions.

## 🚀 Getting Started

1. **Fork the repository**
   - Click the "Fork" button on GitHub
   - Clone your fork locally

2. **Set up the development environment**
   - Follow the [Quick Start Guide](docs/QUICKSTART.md)
   - Install all dependencies
   - Build the project in Debug mode

3. **Create a feature branch**
   ```bash
   git checkout -b feature/your-feature-name
   ```

## 🛠️ Development Workflow

### 1. Make Your Changes

- Write clean, readable code
- Follow the coding standards below
- Add comments for complex logic
- Update documentation when needed

### 2. Run Tests

Before submitting, ensure all tests pass:

```bash
# Run all tests
./scripts/run_tests.sh

# Run tests with verbose output
ctest --test-dir build/host/Debug --output-on-failure --verbose
```

### 3. Build and Verify

```bash
# Build in Release mode
./scripts/build_host.sh Release

# Check for warnings
grep -r "warning:" build/host/Release/
```

### 4. Commit Your Changes

```bash
git add .
git commit -m "feat: add new feature"
```

## 📝 Coding Standards

### Google C++ Style Guide

We follow the [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html).

### Naming Conventions

- **Classes**: PascalCase (`CatalogManager`)
- **Functions/Methods**: camelCase (`downloadFile()`)
- **Variables**: camelCase (`fileSize`)
- **Constants**: UPPER_SNAKE_CASE (`MAX_DOWNLOAD_SIZE`)
- **Namespaces**: lower_snake_case (`pkgi::core`)

### Code Style

- Use 2 spaces for indentation
- Use `const` and `constexpr` where appropriate
- Use `nullptr` instead of `NULL`
- Use `auto` for local variables when type is clear
- Use range-based for loops
- Use `std::string` instead of C strings
- Use `std::vector` instead of raw arrays

### Documentation

- Add comments for all public functions
- Document parameters and return values
- Use Doxygen format for API documentation
- Include examples for complex functions

## 🧪 Testing

### Test Requirements

- All new features must have tests
- Bug fixes must have regression tests
- Tests should cover edge cases
- Tests should be deterministic

### Writing Tests

1. Create test files in `tests/` directory
2. Use the test framework (catch2 or similar)
3. Follow the existing test patterns
4. Run tests locally before submitting

### Test Coverage

We aim for 100% test coverage. Run tests with:

```bash
# Run all tests
./scripts/run_tests.sh

# Check coverage
lcov --capture --directory build/host/Debug --output-file coverage.info
genhtml coverage.info --output-directory coverage
```

## 📤 Pull Request Process

### Before Submitting

1. ✅ All tests pass
2. ✅ No compilation warnings
3. ✅ Code follows style guidelines
4. ✅ Documentation updated
5. ✅ Changes are atomic and focused

### PR Template

When creating a PR, include:

- Clear description of changes
- Type of change (bug fix, new feature, etc.)
- Related issues
- Checklist items completed
- Screenshots (for UI changes)

### Review Process

1. Maintainers will review your PR
2. Address any feedback or comments
3. Update your branch as needed
4. Once approved, it will be merged

## 📚 Additional Resources

- [Quick Start Guide](docs/QUICKSTART.md)
- [GitHub Setup Guide](docs/GITHUB_SETUP.md)
- [Security Audit Report](docs/AUDIT.md)
- [CMake Documentation](https://cmake.org/documentation/)
- [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html)

## 💡 Tips

- Small, focused PRs are easier to review
- Include screenshots for UI changes
- Test on all supported platforms
- Run linters and formatters
- Update CHANGELOG if applicable

## 🎯 Getting Help

If you have questions:

- Check the documentation
- Search existing issues
- Ask in GitHub Discussions
- Contact maintainers

---

Thank you for contributing to PKGi+ Ultimate! 🚀
# GitHub Repository Setup Guide

Complete step-by-step instructions for creating and configuring the PKGi+ Ultimate GitHub repository.

## Prerequisites

- GitHub account
- Git installed locally
- SSH key configured (or HTTPS access set up)

---

## 1. Create the Repository

### Option A: Via GitHub Web Interface

1. Log in to [github.com](https://github.com)
2. Click **New repository**
3. Fill in the form:
   - **Repository name**: `pkgi-ultimate`
   - **Description**: PKGi+ Ultimate - Professional PS4 Homebrew Manager
   - **Visibility**: Public (recommended for open-source projects)
   - **Initialize with**: Uncheck all options (we have a complete repository)
4. Click **Create repository**

### Option B: Via Command Line

```bash
# Clone a new empty repository
git init
git remote add origin https://github.com/YOUR_USERNAME/pkgi-ultimate.git

# Or if you already have a local repo:
git remote add origin https://github.com/YOUR_USERNAME/pkgi-ultimate.git
git push -u origin main
```

---

## 2. Configure GitHub Security Settings

### Enable Branch Protection

1. Go to **Settings** → **Branches**
2. Click **Add rule**
3. Configure:
   - **Branch name pattern**: `main` (or `master`)
   - **Require pull request reviews before merging**: ✅
   - **Require status checks to pass before merging**: ✅
   - **Status checks**:
     - `Build & Test (Ubuntu)`
     - `Build & Test (Windows)`
   - **Require branches to be up to date before merging**: ✅
   - **Do not allow bypassing the above settings**: ✅
4. Click **Create**

### Set up Branch Protection for Pull Requests

1. In the same branch protection settings, add:
   - **Require status checks to pass before merging**: ✅
   - **Require branches to be up to date before merging**: ✅
   - **Do not allow bypassing the above settings**: ✅
2. Click **Create**

---

## 3. Configure GitHub Actions

### Create Workflow File

1. In the repository, create the directory: `.github/workflows/`
2. Create the file: `.github/workflows/build.yml`
3. Copy the workflow content from the repository (already created)

### Set Up Dependencies

**For Linux builds:**
```bash
# The workflow uses apt packages that are cached automatically
# No additional configuration needed
```

**For Windows builds:**
```bash
# Ensure vcpkg is installed on the runner
# The workflow handles this automatically
```

### Enable GitHub Actions

1. Go to **Settings** → **Actions** → **General**
2. Under **Workflow permissions**, select:
   - **Read and write permissions** (for creating releases)
3. Click **Save**

---

## 4. Configure GitHub Releases

### Create a Release

1. Go to **Releases** → **Create a new release**
2. **Tag version**: `v1.0.0`
3. **Choose a tag**: Create new tag `v1.0.0` pointing to `main`
4. **Release title**: PKGi+ Ultimate v1.0.0
5. **Description**: (auto-generated from workflow)
6. **Add release assets**: The workflow will upload built binaries
7. Click **Publish release**

### Configure Release Assets

The GitHub Actions workflow will automatically:
- Build for Ubuntu and Windows
- Create ZIP archives for each platform
- Upload them as release assets
- Generate release notes automatically

---

## 5. Configure GitHub Pages (Optional)

For documentation website:

1. Go to **Settings** → **Pages**
2. **Source**: Deploy from a branch
3. **Branch**: `main` / `root` (or `/docs` if you have docs there)
4. **Folder**: `/ (root)`
5. Click **Save**

---

## 6. Add Repository Topics

1. Go to **Settings** → **About**
2. **Topics** (add comma-separated):
   - `ps4`
   - `homebrew`
   - `ps5` (if applicable)
   - `gaming`
   - `game-manager`
   - `pkg-manager`
   - `c++`
   - `cross-platform`
   - `download-manager`
   - `goldhen`

---

## 7. Set Up Pull Request Templates

### Create Pull Request Template

1. Create directory: `.github/`
2. Create file: `.github/pull_request_template.md`
3. Add template:

```markdown
## Description
Brief description of changes

## Type of Change
- [ ] Bug fix
- [ ] New feature
- [ ] Breaking change
- [ ] Documentation update
- [ ] Other

## Checklist
- [ ] Code follows the project's style guidelines
- [ ] I have performed a self-review of my code
- [ ] I have commented my code, particularly in hard-to-understand areas
- [ ] My changes generate no new warnings
- [ ] I have updated the documentation if necessary
- [ ] I have added tests that prove my fix is effective
- [ ] New and existing tests pass locally with my changes

## Related Issues
Fixes #XX
```

---

## 8. Set Up Issue Templates

### Bug Report Template

Create `.github/ISSUE_TEMPLATE/bug_report.md`:

```markdown
---
name: Bug report
about: Create a report to help us improve
title: '[BUG] '
labels: bug
assignees: ''
---

## Description
Brief description of the bug

## Steps to Reproduce
1. Go to '...'
2. Click on '....'
3. Scroll down to '....'
4. See error

## Expected Behavior
What should have happened

## Actual Behavior
What actually happened

## Environment
- OS: [e.g. Ubuntu 22.04, Windows 11]
- Version: [e.g. v1.0.0]
- Build type: [e.g. Release, Debug]

## Logs
```text
Paste relevant logs here
```

## Screenshots
If applicable, add screenshots to help explain your problem
```

### Feature Request Template

Create `.github/ISSUE_TEMPLATE/feature_request.md`:

```markdown
---
name: Feature request
about: Suggest an improvement for PKGi+ Ultimate
title: '[FEATURE] '
labels: enhancement
assignees: ''
---

## Description
Describe the feature you'd like to see

## Use Case
How would this feature be useful to you?

## Proposed Solution
Describe how you would implement this feature

## Alternatives
What other approaches have you considered?

## Additional Context
Add any other context or screenshots about the feature request here
```

---

## 9. Set Up Code of Conduct

Create `.github/CODE_OF_CONDUCT.md`:

```markdown
# Contributor Covenant Code of Conduct

## Our Pledge

In the interest of fostering an open and welcoming environment, we as contributors and maintainers pledge to making participation in our project and our community a harassment-free experience for everyone, regardless of age, body size, disability, ethnicity, gender identity and expression, level of experience, education, socio-economic status, nationality, personal appearance, race, religion, or sexual identity and orientation.

## Our Standards

Examples of behavior that contributes to creating a positive environment include:

* Using welcoming and inclusive language
* Being respectful of differing viewpoints and experiences
* Gracefully accepting constructive criticism
* Focusing on what is best for the community
* Showing empathy towards other community members

Examples of unacceptable behavior by participants include:

* The use of sexualized language or imagery and unwelcome sexual attention or advances
* Trolling, insulting/derogatory comments, and personal or political attacks
* Public or private harassment
* Publishing others' private information, such as a physical or electronic address, without explicit permission
* Other conduct which could reasonably be considered inappropriate in a professional setting

## Our Responsibilities

Project maintainers are responsible for clarifying the standards of acceptable behavior and are expected to take appropriate and fair corrective action in response to any instances of unacceptable behavior.

Project maintainers have the right and responsibility to remove, edit, or reject comments, commits, code, wiki edits, issues, and other contributions that are not aligned with this Code of Conduct, or to ban temporarily or permanently any contributor for other behaviors that they deem inappropriate, threatening, offensive, or harmful.

## Scope

This Code of Conduct applies both within project spaces and in public spaces when an individual is representing the project or its community. Examples of representing a project or community include using an official project e-mail address, posting via an official social media account, or acting as an appointed representative at an online or offline event. Representation of a project may be further defined and clarified by project maintainers.

## Enforcement

Instances of abusive, harassing, or otherwise unacceptable behavior may be reported by contacting the project team at [your-email@example.com]. All complaints will be reviewed and investigated and will result in a response that is deemed necessary and appropriate to the circumstances. The project team is obligated to maintain confidentiality with regard to the reporter of an incident. Further details of specific enforcement policies may be posted separately.

Project maintainers who do not follow or cannot enforce the Code of Conduct in good faith may face temporary or permanent repercussions as determined by other members of the project's leadership.

## Attribution

This Code of Conduct is adapted from the [Contributor Covenant][homepage], version 1.4, available at [https://contributor-covenant.org/version/1/4/][version]

[homepage]: https://contributor-covenant.org
[version]: https://contributor-covenant.org/version/1/4/
```

---

## 10. Final Verification Checklist

- [ ] Repository created and initialized
- [ ] `.github/workflows/build.yml` uploaded
- [ ] Branch protection rules configured
- [ ] GitHub Actions enabled with proper permissions
- [ ] Repository topics added
- [ ] Pull Request template created
- [ ] Issue templates created (bug report, feature request)
- [ ] Code of Conduct added
- [ ] README.md properly formatted
- [ ] LICENSE file included
- [ ] CONTRIBUTING.md created
- [ ] SECURITY.md created
- [ ] All files committed and pushed

---

## 11. Promote the Repository

### Add to Your Profile

1. Go to your GitHub profile
2. Click on **Repositories**
3. Find `pkgi-ultimate`
4. Click the **Star** button ⭐

### Share on Social Media

- Post on Twitter/X: "Just released PKGi+ Ultimate - a professional PS4 homebrew manager built with C++ and SDL2!"
- Share on Reddit: r/PS4Homebrew
- Add to GitHub trending section

### Write a Blog Post

Create a comprehensive blog post covering:
- What PKGi+ Ultimate is
- Key features and improvements
- Technical highlights
- Installation instructions
- Screenshots and demos

---

## Troubleshooting

### Issue: GitHub Actions not running

**Solution**: Check that:
- Workflow file is in `.github/workflows/`
- Workflow is enabled in Settings → Actions
- Branch protection allows CI checks

### Issue: Release assets not uploading

**Solution**:
- Ensure workflow permissions are set to "Read and write permissions"
- Check that the workflow completes successfully
- Verify tag format matches the pattern `v*` in workflow

### Issue: Build failing on Windows

**Solution**:
- The workflow uses vcpkg for dependencies
- Ensure vcpkg is properly installed on the runner
- Check that vcpkg manifest mode is enabled

---

## Additional Resources

- [GitHub Documentation](https://docs.github.com/en)
- [GitHub Actions Documentation](https://docs.github.com/en/actions)
- [CMake Documentation](https://cmake.org/documentation/)
- [vcpkg Documentation](https://vcpkg.io/en/)

---

**Last Updated**: December 2026

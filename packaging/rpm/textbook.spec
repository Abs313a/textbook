Name:           textbook
Version:        0.1.0
Release:        1%{?dist}
Summary:        Text editor for config files on the dwm-titus desktop
License:        MIT
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake
BuildRequires:  gcc-c++
BuildRequires:  desktop-file-utils
BuildRequires:  cmake(Qt6Core)
BuildRequires:  cmake(Qt6DBus)
BuildRequires:  cmake(Qt6Gui)
BuildRequires:  cmake(Qt6Qml)
BuildRequires:  cmake(Qt6Quick)
BuildRequires:  cmake(Qt6QuickControls2)
BuildRequires:  cmake(Qt6Test)
# For the tests: text to measure, and a bus of their own.
BuildRequires:  dejavu-sans-mono-fonts
BuildRequires:  dbus-daemon

# Loaded when it runs rather than linked: the QML modules, and the plugin that
# draws the SVG window icon.
Requires:       qt6-qtdeclarative%{?_isa}
Requires:       qt6-qtsvg%{?_isa}
Requires:       hicolor-icon-theme
# The Open and Save As dialogs are the desktop's own.
Recommends:     xdg-desktop-portal

%description
Textbook is a text editor for config files, with the keys every other editor
has: Ctrl+S saves, Ctrl+Z undoes and Ctrl+F finds. It saves atomically, never
over a change it hasn't shown, and follows the active dwm-titus theme.

%prep
%autosetup

%build
%cmake
%cmake_build

%install
%cmake_install

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/%{name}.desktop
%ctest

%files
%license %{_datadir}/licenses/%{name}/
%doc README.md
%{_bindir}/%{name}
%{_datadir}/applications/%{name}.desktop
%{_datadir}/icons/hicolor/scalable/apps/%{name}.svg

%changelog
* Fri Dec 25 2026 Abs313a <abs.898a@gmail.com> - 0.1.0-1
- First package

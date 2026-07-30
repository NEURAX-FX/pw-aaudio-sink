#!/usr/bin/env bash
set -euo pipefail

readonly package_name=pw-aaudio-sink-hybris
readonly script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
readonly config_home=${XDG_CONFIG_HOME:-$HOME/.config}
readonly state_root=${XDG_STATE_HOME:-$HOME/.local/state}/$package_name
readonly backup_root=$state_root/backups
readonly active_file=$state_root/active
readonly pipewire_config=$config_home/pipewire/pipewire.conf.d/90-aaudio-direct.conf
readonly service_dropin=$config_home/systemd/user/pipewire.service.d/90-aaudio-hybris.conf

usage() {
    cat <<'EOF'
Usage:
  ./install.sh rpm <path-to-rpm>
  ./install.sh nix [path-to-default.nix]
  ./install.sh uninstall

Installs or builds the package, activates the stable 96 kHz PipeWire config,
and restarts the user audio services. The uninstall command restores the files
that existed before the first activation; it does not remove the RPM or Nix
store object.
EOF
}

die() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

require_aarch64() {
    [[ $(uname -m) == aarch64 ]] || die 'this package supports aarch64 only'
}

backup_file() {
    local source=$1
    local key=$2
    local destination=$3

    if [[ -e $source || -L $source ]]; then
        cp -a "$source" "$destination/$key"
        touch "$destination/$key.present"
    fi
}

prepare_backup() {
    local timestamp

    if [[ -f $active_file ]]; then
        # shellcheck disable=SC1090
        source "$active_file"
        [[ -n ${backup_dir:-} && -d $backup_dir ]] ||
            die "active backup is missing: ${backup_dir:-unset}"
        printf '%s\n' "$backup_dir"
        return
    fi

    timestamp=$(date -u +%Y%m%dT%H%M%SZ)
    backup_dir=$backup_root/$timestamp
    mkdir -p "$backup_dir"
    backup_file "$pipewire_config" pipewire.conf "$backup_dir"
    backup_file "$service_dropin" service.conf "$backup_dir"
    printf '%s\n' "$backup_dir"
}

write_dropin() {
    local mode=$1
    local library_root=$2
    local prefix=$3
    local temporary

    temporary=$(mktemp)
    {
        printf '[Service]\n'
        printf 'Environment="HYBRIS_LINKER_DIR=%s/pw-aaudio-sink-hybris/libhybris/linker"\n' \
            "$library_root"
        if [[ $mode == nix ]]; then
            printf 'Environment="SPA_PLUGIN_DIR=%s/lib/spa-0.2:/usr/lib64/spa-0.2"\n' \
                "$prefix"
        fi
    } > "$temporary"
    install -D -m 0644 "$temporary" "$service_dropin"
    rm -f "$temporary"
}

write_active_state() {
    local mode=$1
    local prefix=$2
    local backup_dir=$3
    local temporary

    mkdir -p "$state_root"
    temporary=$(mktemp "$state_root/.active.XXXXXX")
    {
        printf 'mode=%q\n' "$mode"
        printf 'prefix=%q\n' "$prefix"
        printf 'backup_dir=%q\n' "$backup_dir"
    } > "$temporary"
    mv "$temporary" "$active_file"
}

restart_services() {
    if command -v servicectl >/dev/null 2>&1; then
        servicectl --user --force restart pipewire.service
        servicectl --user --force restart wireplumber.service || true
        servicectl --user --force restart pipewire-pulse.service || true
    elif command -v systemctl >/dev/null 2>&1; then
        systemctl --user daemon-reload
        systemctl --user restart pipewire.service
        systemctl --user restart wireplumber.service || true
        systemctl --user restart pipewire-pulse.service || true
    else
        die 'neither servicectl nor systemctl is available'
    fi
}

wait_for_sink() {
    local attempt

    command -v wpctl >/dev/null 2>&1 || die 'wpctl is required for activation'
    for attempt in $(seq 1 150); do
        if wpctl status 2>/dev/null | grep -q 'AAudio Output'; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

activate() {
    local mode=$1
    local prefix=$2
    local library_root
    local plugin
    local config_source
    local backup_dir

    if [[ $mode == rpm ]]; then
        library_root=/usr/lib64
    else
        library_root=$prefix/lib
    fi

    plugin=$library_root/spa-0.2/aaudio/libspa-aaudio.so
    config_source=$prefix/share/pw-aaudio-sink-hybris/90-aaudio-direct.conf
    [[ -f $plugin ]] || die "SPA plugin is missing: $plugin"
    [[ -f $library_root/pw-aaudio-sink-hybris/libhybris-common.so.1.0.0 ]] ||
        die "libhybris common runtime is missing under $library_root"
    [[ -f $library_root/pw-aaudio-sink-hybris/libhybris/linker/q.so ]] ||
        die "libhybris Android linker is missing under $library_root"
    [[ -f $config_source ]] || die "PipeWire config is missing: $config_source"

    backup_dir=$(prepare_backup)
    install -D -m 0644 "$config_source" "$pipewire_config"
    write_dropin "$mode" "$library_root" "$prefix"
    write_active_state "$mode" "$prefix" "$backup_dir"
    restart_services

    if ! wait_for_sink; then
        printf 'error: aaudio_output did not appear; backup retained at %s\n' \
            "$backup_dir" >&2
        exit 1
    fi

    printf 'activated %s from %s\n' "$package_name" "$prefix"
    printf 'backup: %s\n' "$backup_dir"
}

restore_file() {
    local backup_dir=$1
    local key=$2
    local destination=$3

    mkdir -p "$(dirname "$destination")"
    rm -f "$destination"
    if [[ -e $backup_dir/$key.present ]]; then
        cp -a "$backup_dir/$key" "$destination"
    fi
}

deactivate() {
    [[ -f $active_file ]] || die 'no active installer state was found'
    # shellcheck disable=SC1090
    source "$active_file"
    [[ -n ${backup_dir:-} && -d $backup_dir ]] ||
        die "active backup is missing: ${backup_dir:-unset}"

    restore_file "$backup_dir" pipewire.conf "$pipewire_config"
    restore_file "$backup_dir" service.conf "$service_dropin"
    rm -f "$active_file"
    restart_services
    printf 'restored user configuration from %s\n' "$backup_dir"
}

main() {
    local command=${1:-}
    local rpm_path
    local expression
    local prefix

    case $command in
        -h|--help|help)
            usage
            ;;
        rpm)
            require_aarch64
            [[ $# -eq 2 ]] || die 'rpm mode requires exactly one RPM path'
            rpm_path=$(realpath -e "$2")
            sudo dnf install -y "$rpm_path"
            activate rpm /usr
            ;;
        nix)
            require_aarch64
            [[ $# -le 2 ]] || die 'nix mode accepts at most one expression path'
            expression=$(realpath -e "${2:-$script_dir/default.nix}")
            prefix=$(nix-build "$expression" --no-out-link)
            [[ $prefix == /nix/store/* ]] || die "unexpected Nix output: $prefix"
            activate nix "$prefix"
            ;;
        uninstall)
            [[ $# -eq 1 ]] || die 'uninstall mode accepts no additional arguments'
            deactivate
            ;;
        *)
            usage >&2
            exit 2
            ;;
    esac
}

main "$@"

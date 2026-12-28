REQUIRE_IMAGE_METADATA=1
RAMFS_COPY_BIN='fitblk fit_check_sign'

platform_do_upgrade() {
	case "$(board_name)" in
	tplink,xc220-g3v)
		PART_NAME="firmware"
		default_do_upgrade "$1"
		;;
	*)
		fit_do_upgrade "$1"
		;;
	esac
}

platform_check_image() {
	[ "$#" -eq 1 ] || return 1

	case "$(board_name)" in
	tplink,xc220-g3v)
		local magic="$(get_magic_long "$1")"
		[ "$magic" = "d00dfeed" ] || {
			echo "Invalid FIT image magic: $magic"
			return 74
		}
		return 0
		;;
	*)
		fit_check_image "$1"
		;;
	esac
}

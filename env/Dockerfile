# Lean x86_64 Linux build environment for QNX SDP 8.0 on Apple Silicon Macs.
# QNX SDP 8.0 host tools only ship for Linux/Windows x86_64, so we run them
# under Docker's amd64 emulation. The SDP itself lives on the Mac at ~/qnx800
# and is bind-mounted in; nothing QNX-licensed is baked into the image.
FROM --platform=linux/amd64 ubuntu:22.04

ARG USERNAME=dev
ARG USER_UID=501
ARG USER_GID=20

ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8

RUN apt-get update && apt-get install -y --no-install-recommends \
        bash ca-certificates curl git make cmake ninja-build file \
        python3 python3-pip xz-utils unzip zip cpio bzip2 \
        openssh-client sudo less vim-tiny procps \
        libgtk-3-0 libxtst6 libxrender1 libxi6 libnss3 libasound2 \
    && rm -rf /var/lib/apt/lists/*

# Match the Mac user's uid/gid so files written to the bind mounts stay yours.
# macOS gid 20 ("staff") collides with Ubuntu's "dialout"; reuse it.
RUN (getent group ${USER_GID} || groupadd -g ${USER_GID} ${USERNAME}) \
    && useradd -m -u ${USER_UID} -g ${USER_GID} -s /bin/bash ${USERNAME} \
    && echo "${USERNAME} ALL=(ALL) NOPASSWD:ALL" > /etc/sudoers.d/${USERNAME}

USER ${USERNAME}
WORKDIR /home/${USERNAME}

# Source the SDP environment automatically once it's installed.
RUN echo '[ -f ~/qnx800/qnxsdp-env.sh ] && source ~/qnx800/qnxsdp-env.sh' >> ~/.bashrc

CMD ["/bin/bash"]

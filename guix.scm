;;; guix.scm - paquet Guix de gAgent, construit depuis cette copie du dépôt
;;;
;;;   guix build -f guix.scm            construire (et lancer les tests)
;;;   guix shell -D -f guix.scm         environnement de développement
;;;   guix shell -f guix.scm            essayer agentplatform, agentview...
;;;   guix package -f guix.scm          installer dans son profil
;;;
;;; Seuls les fichiers suivis par git sont pris (build/ et dist/ exclus).
;;; S-Planner (planificateur PDDL du module gagent_splanner) est pris sur
;;; Codeberg à un commit fixé ; il n'est nécessaire qu'à la compilation.

(use-modules (guix packages)
             (guix gexp)
             (guix git-download)
             (guix build-system cmake)
             ((guix licenses) #:prefix license:)
             (gnu packages bison)
             (gnu packages boost)
             (gnu packages check)
             (gnu packages cpp)
             (gnu packages flex)
             (gnu packages networking)
             (gnu packages pkg-config)
             (gnu packages python)
             (gnu packages textutils))

(define %source-dir (dirname (current-filename)))

(define s-planner
  (let ((commit "215468649e78d908249f2bb8bc1ebf0c311c47d4")
        (revision "0"))
    (package
      (name "s-planner")
      (version (git-version "0.1.0" revision commit))
      (source (origin
                (method git-fetch)
                (uri (git-reference
                      (url "https://codeberg.org/hdd-robot/S-Planner")
                      (commit commit)))
                (file-name (git-file-name name version))
                (sha256
                 (base32
                  "151anx6j5i6r5x001vwpfwhmsyzacgxi30n1wyqfdx5wps47cypl"))))
      (build-system cmake-build-system)
      (native-inputs
       (list bison catch2-3 flex python))
      ;; Bibliothèque statique : nlohmann/json ne sert qu'à la compiler.
      (inputs
       (list nlohmann-json))
      (home-page "https://codeberg.org/hdd-robot/S-Planner")
      (synopsis "Symbolic PDDL planner with explained plan validation")
      (description
       "S-Planner is a C++17 symbolic planner for PDDL domains, designed for
embodied agents.  It searches plans with A*, greedy best-first or
breadth-first search and the h_add, h_max and h_FF heuristics, validates
plans with an explanation of the failing step, and analyses their causal
links.  It provides the @command{s-planner} command and a C++ library.")
      (license license:gpl3+))))

(package
  (name "gagent")
  (version "3.0.0")
  (source (local-file %source-dir "gagent-checkout"
                      #:recursive? #t
                      #:select? (git-predicate %source-dir)))
  (build-system cmake-build-system)
  (arguments
   (list
    #:configure-flags
    #~(list "-DBUILD_EXAMPLES=OFF" "-DGAGENT_WITH_SPLANNER=ON")
    #:imported-modules `(,@%cmake-build-system-modules
                         (guix build python-build-system))
    #:modules '((guix build cmake-build-system)
                ((guix build python-build-system) #:select (python-version))
                (guix build utils))
    #:phases
    #~(modify-phases %standard-phases
        (replace 'check
          (lambda* (#:key tests? parallel-tests? #:allow-other-keys)
            (when tests?
              ;; Les tests lancent de vrais processus, sockets et files ipc
              ;; dans /tmp : un seul à la fois, pour ne pas se gêner.
              (setenv "HOME" "/tmp")
              (invoke "ctest" "--output-on-failure" "-j" "1"))))
        (add-after 'install 'tidy-layout
          ;; Le projet installe à la racine du préfixe (disposition dist/) :
          ;; on range chaque fichier à sa place habituelle.
          (lambda* (#:key inputs #:allow-other-keys)
            (let* ((site (string-append #$output "/lib/python"
                                        (python-version
                                         (assoc-ref inputs "python"))
                                        "/site-packages"))
                   (share (string-append #$output "/share/gagent"))
                   (doc (string-append #$output "/share/doc/"
                                       #$name "-" #$version)))
              (mkdir-p site)
              (rename-file (string-append #$output "/python/gagent_py")
                           (string-append site "/gagent_py"))
              (delete-file-recursively (string-append #$output "/python"))
              (mkdir-p share)
              (rename-file (string-append #$output "/src")
                           (string-append share "/template"))
              (mkdir-p doc)
              (for-each (lambda (f)
                          (rename-file (string-append #$output "/" f)
                                       (string-append doc "/" f)))
                        '("LICENSE" "README.md"))))))))
  (native-inputs
   (list bison flex pkg-config))
  ;; S-Planner est copié dans libgagent_splanner.so : rien à propager.
  (inputs
   (list python s-planner))
  ;; Dépendances publiques : gAgentConfig.cmake cherche Boost, AgentCore.hpp
  ;; inclut libconfig.h++ et AclMQ.hpp zmq.h (libzmq lié en PUBLIC).
  (propagated-inputs
   (list boost libconfig nlohmann-json zeromq))
  (home-page "https://codeberg.org/hdd-robot/gAgent")
  (synopsis "C++17 library for FIPA multi-agent systems")
  (description
   "gAgent is a C++17 library for building multi-agent systems that follow
the FIPA standards: agents in their own processes, ACL messages over ZeroMQ,
AMS and DF platform services, interaction protocols, a shared environment
with subscriptions, virtual-time simulation, and Python and LLM agents.  It
comes with the @command{agentplatform} daemon and the @command{agentview}
web visualization.")
  (license license:gpl3+))
